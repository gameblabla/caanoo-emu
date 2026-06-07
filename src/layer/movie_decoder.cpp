#include "movie_decoder.h"
#include "runtime.h"
#include "elf_loader.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <string>
#include <thread>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

namespace caanoo {
namespace {

struct MoviePacketRecord {
    std::string name;
    uint32_t off = 0;
    uint32_t size = 0;
    uint32_t external = 0;
};

struct DecodedFrame {
    uint64_t index = 0;
    std::vector<uint8_t> pixels;
};

class FfmpegPipeDecoder {
public:
    ~FfmpegPipeDecoder() { stop(); }

    bool start(const std::string &path, int width, int height, double fps, const std::string &filter) {
        stop();
        path_ = path;
        width_ = width > 0 ? width : 320;
        height_ = height > 0 ? height : 240;
        fps_ = fps > 0.0 ? fps : 29.97;
        frame_size_ = (size_t)width_ * (size_t)height_ * 2u;

        int pfd[2];
        if (pipe(pfd) != 0) {
            std::cerr << "movie: pipe() failed errno=" << errno << "\n";
            return false;
        }
        pid_ = fork();
        if (pid_ < 0) {
            std::cerr << "movie: fork() failed errno=" << errno << "\n";
            close(pfd[0]); close(pfd[1]);
            return false;
        }
        if (pid_ == 0) {
            dup2(pfd[1], STDOUT_FILENO);
            close(pfd[0]);
            close(pfd[1]);
            execlp("ffmpeg", "ffmpeg",
                   "-nostdin", "-hide_banner", "-loglevel", "quiet",
                   "-i", path.c_str(),
                   "-an",
                   "-vf", filter.c_str(),
                   "-pix_fmt", "rgb565le",
                   "-f", "rawvideo",
                   "pipe:1",
                   (char*)nullptr);
            _exit(127);
        }
        close(pfd[1]);
        fd_ = pfd[0];
        stop_requested_ = false;
        eof_ = false;
        reader_ = std::thread([this]{ readerMain(); });
        return true;
    }

    void stop() {
        stop_requested_ = true;
        cv_.notify_all();
        if (fd_ >= 0) {
            close(fd_);
            fd_ = -1;
        }
        if (pid_ > 0) {
            kill(pid_, SIGTERM);
        }
        if (reader_.joinable()) reader_.join();
        if (pid_ > 0) {
            int st = 0;
            waitpid(pid_, &st, 0);
            pid_ = -1;
        }
        std::lock_guard<std::mutex> lock(mu_);
        frames_.clear();
        last_frame_.pixels.clear();
        last_frame_.index = 0;
        next_index_ = 0;
        eof_ = true;
    }

    bool copyFrame(uint64_t wanted, MovieFrameCopy &out) {
        std::unique_lock<std::mutex> lock(mu_);
        if (frames_.empty() && last_frame_.pixels.empty() && !eof_) {
            cv_.wait_for(lock, std::chrono::milliseconds(20));
        }
        while (!frames_.empty() && frames_.front().index + 2 < wanted) {
            last_frame_ = std::move(frames_.front());
            frames_.pop_front();
            cv_.notify_all();
        }
        const DecodedFrame *best = nullptr;
        if (!frames_.empty()) {
            // Prefer an exact-or-nearest future frame. If decoding is behind,
            // use the newest available frame rather than blocking gameplay.
            best = &frames_.front();
            for (const auto &f : frames_) {
                if (f.index <= wanted) best = &f;
                else break;
            }
            while (frames_.size() > 1 && frames_[1].index <= wanted) {
                last_frame_ = std::move(frames_.front());
                frames_.pop_front();
                cv_.notify_all();
            }
            if (!frames_.empty()) best = &frames_.front();
        }
        if (!best && !last_frame_.pixels.empty()) best = &last_frame_;
        if (!best || best->pixels.empty()) return false;
        out.width = width_;
        out.height = height_;
        out.fps = fps_;
        out.rgb565 = best->pixels;
        return true;
    }

    int width() const { return width_; }
    int height() const { return height_; }
    double fps() const { return fps_; }

private:
    void readerMain() {
        std::vector<uint8_t> buf(frame_size_);
        while (!stop_requested_) {
            size_t got = 0;
            while (got < frame_size_ && !stop_requested_) {
                ssize_t n = read(fd_, buf.data() + got, frame_size_ - got);
                if (n > 0) { got += (size_t)n; continue; }
                if (n == 0) { stop_requested_ = true; break; }
                if (errno == EINTR) continue;
                stop_requested_ = true;
                break;
            }
            if (got != frame_size_) break;
            DecodedFrame f;
            f.index = next_index_++;
            f.pixels = buf;
            {
                std::unique_lock<std::mutex> lock(mu_);
                cv_.wait(lock, [&]{ return stop_requested_ || frames_.size() < 180; });
                if (stop_requested_) break;
                frames_.push_back(std::move(f));
            }
            cv_.notify_all();
        }
        {
            std::lock_guard<std::mutex> lock(mu_);
            eof_ = true;
        }
        cv_.notify_all();
    }

    std::string path_;
    int width_ = 320;
    int height_ = 240;
    double fps_ = 29.97;
    size_t frame_size_ = 320u * 240u * 2u;
    int fd_ = -1;
    pid_t pid_ = -1;
    std::thread reader_;
    std::atomic<bool> stop_requested_{false};
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<DecodedFrame> frames_;
    DecodedFrame last_frame_;
    uint64_t next_index_ = 0;
    bool eof_ = true;
};

struct MovieState {
    bool initialized = false;
    bool playing = false;
    bool paused = false;
    bool decoder_available = false;
    // Native Rhythmos MoviePlayer state values, observed from the ARM code:
    //   Init  -> m_State = 3
    //   Play  -> m_State = 0, m_nCount = number of player streams
    //   Pause -> toggles m_State 0 <-> 1 when m_nCount == 1
    //   Stop  -> m_State = 2
    //   Close -> m_State = 3
    // The previous decoder collapsed this to "playing == state 1", which kept
    // the game in its paused/startup gate and prevented notes from advancing.
    uint32_t native_state = 3;
    uint32_t native_count = 0;
    uint32_t start_ms = 0;
    uint32_t paused_ms = 0;
    uint32_t alpha = 255;
    uint32_t pause_calls = 0;
    uint32_t auto_resume_ms = 0;
    bool startup_pause_ignored = false;
    bool first_frame_logged = false;
    bool movie_audio_started = false;
    std::string requested;
    std::string source_file;
    uint32_t sym_state = 0;
    uint32_t sym_count = 0;
    uint32_t sym_cont = 0;
    uint32_t sym_lookup = 0;
    uint32_t sym_slow = 0;
    uint32_t sym_fb_fd = 0;
    std::unique_ptr<FfmpegPipeDecoder> decoder;
    std::mutex mu;
};

MovieState g_movie;

static std::string lowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c){ return (char)std::tolower(c); });
    return s;
}

static std::string shellQuote(const std::string &s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out += "'";
    return out;
}

static bool commandExists(const char *name) {
    std::string cmd = std::string("command -v ") + name + " >/dev/null 2>&1";
    return std::system(cmd.c_str()) == 0;
}

static std::string movieFilterForTransform(const std::string &transform) {
    // The Caanoo/TCPMP MMSP overlay coordinate convention is opposite of the
    // raw host RGB565 frame produced by ffmpeg for Rhythmos' AVI payloads.
    // Rhythmos therefore needs both horizontal and vertical flips.  Keep that
    // as the default but let other games disable or alter it.
    std::string f = "scale=320:240";
    if (transform == "h") f += ",hflip";
    else if (transform == "v") f += ",vflip";
    else if (transform == "hv" || transform == "rotate180") f += ",hflip,vflip";
    return f;
}

static bool readU32LE(const std::vector<uint8_t> &b, size_t off, uint32_t &v) {
    if (off + 4 > b.size()) return false;
    v = (uint32_t)b[off] | ((uint32_t)b[off+1] << 8) | ((uint32_t)b[off+2] << 16) | ((uint32_t)b[off+3] << 24);
    return true;
}

static std::string cleanName(const uint8_t *p, size_t n) {
    size_t len = 0;
    while (len < n && p[len]) ++len;
    return std::string(reinterpret_cast<const char*>(p), len);
}

static bool readWholeFile(const std::filesystem::path &path, std::vector<uint8_t> &out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    std::streamoff n = f.tellg();
    if (n < 0) return false;
    f.seekg(0, std::ios::beg);
    out.resize((size_t)n);
    if (!out.empty()) f.read(reinterpret_cast<char*>(out.data()), n);
    return (bool)f;
}

static std::vector<MoviePacketRecord> readPackageIndex(const std::filesystem::path &index_path) {
    std::vector<uint8_t> bytes;
    if (!readWholeFile(index_path, bytes)) return {};
    uint32_t count = 0;
    if (!readU32LE(bytes, 0, count)) return {};
    constexpr size_t rec_size = 268;
    if (4ull + (uint64_t)count * rec_size > bytes.size()) return {};
    std::vector<MoviePacketRecord> out;
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        size_t off = 4 + (size_t)i * rec_size;
        MoviePacketRecord r;
        r.name = cleanName(bytes.data() + off, 256);
        readU32LE(bytes, off + 256, r.off);
        readU32LE(bytes, off + 260, r.size);
        readU32LE(bytes, off + 264, r.external);
        out.push_back(std::move(r));
    }
    return out;
}

static std::string sanitizePathToken(std::string s) {
    for (char &c : s) {
        unsigned char u = (unsigned char)c;
        if (!(std::isalnum(u) || c == '.' || c == '_' || c == '-')) c = '_';
    }
    if (s.empty()) s = "movie";
    return s;
}

static bool extractFromPackage(const std::filesystem::path &index_path,
                               const std::string &wanted_name,
                               std::string &out_path) {
    auto records = readPackageIndex(index_path);
    if (records.empty()) return false;
    std::string wanted = lowerAscii(std::filesystem::path(wanted_name).filename().string());
    const MoviePacketRecord *match = nullptr;
    for (const auto &r : records) {
        if (lowerAscii(std::filesystem::path(r.name).filename().string()) == wanted ||
            lowerAscii(r.name) == lowerAscii(wanted_name)) { match = &r; break; }
    }
    if (!match && wanted == "video.avi") {
        for (const auto &r : records) {
            if (lowerAscii(std::filesystem::path(r.name).filename().string()) == "video.avi") { match = &r; break; }
        }
    }
    if (!match) return false;

    std::filesystem::path bin_path = index_path; bin_path.replace_extension(".bin");
    std::filesystem::path payload = match->external ? bin_path : index_path;
    std::ifstream f(payload, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    std::streamoff total = f.tellg();
    if (total < 0 || (uint64_t)match->off + match->size > (uint64_t)total) return false;
    f.seekg(match->off, std::ios::beg);

    std::filesystem::path cache = std::filesystem::temp_directory_path() / "caanoo-mesa-layer-movie-cache";
    std::error_code ec;
    std::filesystem::create_directories(cache, ec);
    std::string stem = sanitizePathToken(index_path.parent_path().filename().string() + "_" + match->name);
    std::filesystem::path out = cache / stem;
    bool reuse = false;
    if (std::filesystem::exists(out, ec) && std::filesystem::file_size(out, ec) == match->size) reuse = true;
    if (!reuse) {
        std::ofstream o(out, std::ios::binary | std::ios::trunc);
        if (!o) return false;
        std::vector<char> buf(1 << 20);
        uint32_t remaining = match->size;
        while (remaining) {
            size_t chunk = std::min<size_t>(buf.size(), remaining);
            f.read(buf.data(), (std::streamsize)chunk);
            if ((size_t)f.gcount() != chunk) return false;
            o.write(buf.data(), (std::streamsize)chunk);
            remaining -= (uint32_t)chunk;
        }
        if (!o) return false;
    }
    out_path = out.string();
    return true;
}

static bool findMovieFile(Runtime &rt, const std::string &requested, std::string &out_path) {
    std::string req = requested.empty() ? "video.avi" : requested;
    std::filesystem::path p(req);
    std::error_code ec;
    if (p.is_absolute() && std::filesystem::exists(p, ec)) { out_path = p.string(); return true; }
    if (!rt.options().game_dir.empty()) {
        std::filesystem::path direct = std::filesystem::path(rt.options().game_dir) / p;
        if (std::filesystem::exists(direct, ec)) { out_path = direct.string(); return true; }
    }

    std::vector<std::filesystem::path> candidates;
    std::string last = rt.lastPackageIndexPath();
    if (!last.empty()) candidates.push_back(last);
    if (!rt.options().game_dir.empty()) {
        std::filesystem::path pkg = std::filesystem::path(rt.options().game_dir) / "package";
        if (std::filesystem::is_directory(pkg, ec)) {
            for (auto const &ent : std::filesystem::directory_iterator(pkg, ec)) {
                if (!ent.is_directory()) continue;
                std::filesystem::path idx = ent.path() / (ent.path().filename().string() + ".index");
                if (std::filesystem::exists(idx, ec)) candidates.push_back(idx);
            }
        }
    }
    std::sort(candidates.begin(), candidates.end());
    candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
    for (const auto &idx : candidates) {
        if (extractFromPackage(idx, req, out_path)) {
            std::cerr << "movie: extracted " << req << " from " << idx << " -> " << out_path << "\n";
            return true;
        }
    }
    return false;
}

static bool ffprobeInfo(const std::string &path, int &w, int &h, double &fps) {
    w = 320; h = 240; fps = 29.97;
    if (!commandExists("ffprobe")) return false;
    std::string cmd = "ffprobe -v error -select_streams v:0 -show_entries stream=width,height,avg_frame_rate -of default=noprint_wrappers=1:nokey=1 " + shellQuote(path);
    FILE *fp = popen(cmd.c_str(), "r");
    if (!fp) return false;
    char line[256];
    std::vector<std::string> lines;
    while (fgets(line, sizeof(line), fp)) {
        std::string s(line);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        if (!s.empty()) lines.push_back(s);
    }
    pclose(fp);
    if (lines.size() >= 2) {
        try { w = std::stoi(lines[0]); h = std::stoi(lines[1]); } catch (...) { w = 320; h = 240; }
    }
    if (lines.size() >= 3) {
        auto slash = lines[2].find('/');
        try {
            if (slash != std::string::npos) {
                double a = std::stod(lines[2].substr(0, slash));
                double b = std::stod(lines[2].substr(slash + 1));
                if (a > 0.0 && b > 0.0) fps = a / b;
            } else {
                double v = std::stod(lines[2]);
                if (v > 0.0) fps = v;
            }
        } catch (...) { fps = 29.97; }
    }
    return true;
}


static bool decodeMovieAudioPcm(const std::string &path, std::vector<int16_t> &samples, uint32_t &rate, uint16_t &channels) {
    samples.clear();
    rate = 22050;
    channels = 2;
    if (!commandExists("ffmpeg")) return false;
    std::string cmd = "ffmpeg -nostdin -hide_banner -loglevel error -i " + shellQuote(path) +
                      " -vn -f s16le -acodec pcm_s16le -ac 2 -ar 22050 pipe:1";
    FILE *fp = popen(cmd.c_str(), "r");
    if (!fp) return false;
    std::vector<uint8_t> bytes;
    std::array<uint8_t, 65536> buf{};
    for (;;) {
        size_t n = fread(buf.data(), 1, buf.size(), fp);
        if (n) bytes.insert(bytes.end(), buf.begin(), buf.begin() + (long)n);
        if (n < buf.size()) {
            if (ferror(fp) && errno == EINTR) { clearerr(fp); continue; }
            break;
        }
    }
    int status = pclose(fp);
    if (bytes.size() < sizeof(int16_t) * channels) return false;
    bytes.resize(bytes.size() & ~1ull);
    samples.resize(bytes.size() / sizeof(int16_t));
    std::memcpy(samples.data(), bytes.data(), bytes.size());
    if (status != 0 && samples.empty()) return false;
    return true;
}


static void cacheMovieSymbols(const ElfLoader &elf) {
    g_movie.sym_state = elf.findSymbolValue("_ZN11MoviePlayer7m_StateE");
    g_movie.sym_count = elf.findSymbolValue("_ZN11MoviePlayer8m_nCountE");
    g_movie.sym_cont = elf.findSymbolValue("_ZN11MoviePlayer7m_bContE");
    g_movie.sym_lookup = elf.findSymbolValue("_ZN11MoviePlayer8m_lookupE");
    g_movie.sym_slow = elf.findSymbolValue("_ZN11MoviePlayer12m_slow_videoE");
    g_movie.sym_fb_fd = elf.findSymbolValue("_ZN11MoviePlayer5fb_fdE");
}

static void writeMovieGlobalsCached(Runtime &rt, int state, int count, int cont) {
    auto writeAddr = [&](uint32_t a, uint32_t value) {
        if (a && rt.mem().isMapped(a, 4)) rt.mem().write32(a, value);
    };
    writeAddr(g_movie.sym_state, (uint32_t)state);
    writeAddr(g_movie.sym_count, (uint32_t)count);
    writeAddr(g_movie.sym_cont, (uint32_t)cont);
    writeAddr(g_movie.sym_lookup, 0);
    writeAddr(g_movie.sym_slow, 0);
    writeAddr(g_movie.sym_fb_fd, 32);
}

static void writeMovieGlobals(const ElfLoader &elf, Runtime &rt, int state, int count, int cont) {
    cacheMovieSymbols(elf);
    auto writeSym = [&](const char *name, uint32_t value) {
        uint32_t a = elf.findSymbolValue(name);
        if (a && rt.mem().isMapped(a, 4)) rt.mem().write32(a, value);
    };
    auto writeBlock = [&](const char *name, const uint32_t *values, size_t words) {
        uint32_t a = elf.findSymbolValue(name);
        if (a && rt.mem().isMapped(a, (uint32_t)words * 4u)) {
            for (size_t i = 0; i < words; ++i) rt.mem().write32(a + (uint32_t)i * 4u, values[i]);
        }
    };

    // Keep the Caanoo MoviePlayer globals internally consistent.  Rhythmos'
    // gameplay code does not only call MoviePlayer methods; it also relies on
    // these statics having the side effects produced by the TCPMP/MMSP path.
    // m_bCont is especially important: native TCPMP changes it from the
    // PlayerNotify() callback when the player property/event 50 changes.  The
    // host decoder has no native player thread, so it must synthesize a
    // ready/continue value at the same logical points or Rhythmos remains in
    // the stage pre-start gate with no notes.
    writeSym("_ZN11MoviePlayer7m_StateE", (uint32_t)state);
    writeSym("_ZN11MoviePlayer8m_nCountE", (uint32_t)count);
    writeSym("_ZN11MoviePlayer7m_bContE", (uint32_t)cont);
    writeSym("_ZN11MoviePlayer8m_lookupE", 0);
    writeSym("_ZN11MoviePlayer12m_slow_videoE", 0);
    writeSym("_ZN11MoviePlayer5fb_fdE", 32);

    const uint32_t dev_enable[3] = {0, 0, 1};
    const uint32_t video_priority[2] = {0, 1};
    writeBlock("_ZN11MoviePlayer9DevEnableE", dev_enable, 3);
    writeBlock("_ZN11MoviePlayer13VideoPriorityE", video_priority, 2);
}

static void writeMovieAlphaGlobals(const ElfLoader &elf, Runtime &rt, uint32_t alpha) {
    auto writeBlock = [&](const char *name, const uint32_t *values, size_t words) {
        uint32_t a = elf.findSymbolValue(name);
        if (a && rt.mem().isMapped(a, (uint32_t)words * 4u)) {
            for (size_t i = 0; i < words; ++i) rt.mem().write32(a + (uint32_t)i * 4u, values[i]);
        }
    };
    const uint32_t tp_color[4] = {0, 0, 1, 1};
    const uint32_t layer_alpha[4] = {0, alpha, 1, 1};
    writeBlock("_ZN11MoviePlayer7TpColorE", tp_color, 4);
    writeBlock("_ZN11MoviePlayer10LayerAlphaE", layer_alpha, 4);
}

} // namespace

void moviePlayerInitHostDecoder(Runtime &rt, const ElfLoader &elf) {
    std::lock_guard<std::mutex> lock(g_movie.mu);
    if (!g_movie.decoder) g_movie.decoder = std::make_unique<FfmpegPipeDecoder>();
    else g_movie.decoder->stop();
    g_movie.initialized = true;
    g_movie.playing = false;
    g_movie.paused = false;
    g_movie.decoder_available = false;
    g_movie.start_ms = 0;
    g_movie.paused_ms = 0;
    g_movie.native_state = 3;
    g_movie.native_count = 0;
    g_movie.requested.clear();
    g_movie.source_file.clear();
    g_movie.auto_resume_ms = 0;
    g_movie.startup_pause_ignored = false;
    writeMovieGlobals(elf, rt, g_movie.native_state, g_movie.native_count, 0);
    writeMovieAlphaGlobals(elf, rt, g_movie.alpha);
    if (rt.options().trace_hostcalls) std::cerr << "movie: decoder Init\n";
}

uint32_t moviePlayerPlayHostDecoder(Runtime &rt, const ElfLoader &elf) {
    std::string requested = rt.r(0) ? rt.mem().readCString(rt.r(0)) : std::string("video.avi");
    std::string source;
    bool found = findMovieFile(rt, requested, source);
    int w = 320, h = 240;
    double fps = 29.97;
    if (found) ffprobeInfo(source, w, h, fps);
    if (w <= 0 || h <= 0) { w = 320; h = 240; }
    // The Caanoo overlay is 320x240; the ffmpeg pipe scales to this size so
    // the GLES background uploader can remain simple and backend-independent.
    w = 320; h = 240;

    // Rhythmos packages carry their playable chart audio as BMS-referenced WAV
    // records in the stage package.  The AVI audio stream is not the gameplay
    // music path on the Caanoo build (and for several packages it is silent or
    // unsuitable), so the host movie decoder owns video only.  SDL_mixer chunk
    // playback below remains responsible for all audible stage timing.
    bool audio_found = false;

    {
    std::lock_guard<std::mutex> lock(g_movie.mu);
    if (!g_movie.decoder) g_movie.decoder = std::make_unique<FfmpegPipeDecoder>();
    else g_movie.decoder->stop();
    g_movie.initialized = true;
    g_movie.playing = true;
    g_movie.paused = false;
    g_movie.decoder_available = false;
    g_movie.start_ms = rt.millisecondsSinceStart();
    g_movie.paused_ms = 0;
    g_movie.native_state = 0;
    g_movie.native_count = 1;
    g_movie.pause_calls = 0;
    g_movie.auto_resume_ms = 0;
    g_movie.startup_pause_ignored = false;
    g_movie.first_frame_logged = false;
    g_movie.requested = requested;
    g_movie.source_file = source;
    if (found && commandExists("ffmpeg")) {
        std::string filter = movieFilterForTransform(rt.options().movieplayer_transform);
        g_movie.decoder_available = g_movie.decoder->start(source, w, h, fps, filter);
    }
    // Native Play() registers the player callback and starts the stream.  The
    // callback normally reports property 50 to MoviePlayer::m_bCont shortly
    // afterwards.  Synthesize the ready value here so stage code does not wait
    // forever for a TCPMP callback that no longer exists.
    writeMovieGlobals(elf, rt, g_movie.native_state, g_movie.native_count, 1);
    writeMovieAlphaGlobals(elf, rt, g_movie.alpha);
    std::cerr << "movie: decoder Play(\"" << requested << "\") source="
              << (found ? source : std::string("<not found>"))
              << " fps=" << fps
              << " transform=" << rt.options().movieplayer_transform
              << " decoder=" << (g_movie.decoder_available ? "ffmpeg" : "sync-only")
              << " audio=" << (audio_found ? "ffmpeg" : "none")
              << " state=" << g_movie.native_state << " count=" << g_movie.native_count
              << " cont=1 -> 0\n";
    }
    hostAudioStopMovie();
    {
        std::lock_guard<std::mutex> lock(g_movie.mu);
        g_movie.movie_audio_started = false;
    }
    return 0;
}

uint32_t moviePlayerStopHostDecoder(Runtime &rt, const ElfLoader &elf) {
    std::lock_guard<std::mutex> lock(g_movie.mu);
    if (g_movie.decoder) g_movie.decoder->stop();
    hostAudioStopMovie();
    g_movie.movie_audio_started = false;
    g_movie.playing = false;
    g_movie.paused = false;
    g_movie.decoder_available = false;
    g_movie.native_state = 2;
    g_movie.native_count = 0;
    writeMovieGlobals(elf, rt, g_movie.native_state, g_movie.native_count, 0);
    return 0;
}

uint32_t moviePlayerCloseHostDecoder(Runtime &rt, const ElfLoader &elf) {
    std::lock_guard<std::mutex> lock(g_movie.mu);
    if (g_movie.decoder) g_movie.decoder->stop();
    g_movie.initialized = false;
    g_movie.playing = false;
    g_movie.paused = false;
    g_movie.decoder_available = false;
    g_movie.start_ms = 0;
    g_movie.paused_ms = 0;
    g_movie.alpha = 255;
    g_movie.pause_calls = 0;
    g_movie.auto_resume_ms = 0;
    g_movie.startup_pause_ignored = false;
    g_movie.first_frame_logged = false;
    g_movie.movie_audio_started = false;
    hostAudioStopMovie();
    g_movie.native_state = 3;
    g_movie.native_count = 0;
    g_movie.requested.clear();
    g_movie.source_file.clear();
    writeMovieGlobals(elf, rt, g_movie.native_state, g_movie.native_count, 0);
    return 0;
}

uint32_t moviePlayerPauseHostDecoder(Runtime &rt, const ElfLoader &elf) {
    std::lock_guard<std::mutex> lock(g_movie.mu);
    if (!g_movie.playing || g_movie.native_count != 1 || (g_movie.native_state != 0 && g_movie.native_state != 1)) {
        std::cerr << "movie: decoder Pause ignored state=" << g_movie.native_state
                  << " count=" << g_movie.native_count << "\n";
        writeMovieGlobals(elf, rt, g_movie.native_state, g_movie.native_count, g_movie.playing ? 1 : 0);
        return (uint32_t)-4;
    }

    g_movie.pause_calls++;
    const std::string &pause_mode = rt.options().movieplayer_startup_pause;
    if (g_movie.pause_calls == 1 && g_movie.native_state == 0 && pause_mode == "ignore-startup") {
        // Rhythmos issues one Pause() immediately after Play() as part of the
        // Caanoo TCPMP/MMSP startup handshake.  The native code still changes
        // MoviePlayer::m_State to 1 at this point, and a later Pause() toggles
        // it back to 0 when stage audio starts.  The previous workaround kept
        // m_State at 0, so the later Pause() incorrectly paused the host video
        // at the bright ~3 s frame: gameplay progressed, but the background
        // looked like a static white plane.  Mirror the native state transition
        // for the game, but do not freeze the host decoder clock during this
        // startup-only pause.
        g_movie.native_state = 1;
        g_movie.paused = false;
        g_movie.paused_ms = 0;
        g_movie.startup_pause_ignored = true;
        hostAudioPauseMovie(false);
        writeMovieGlobals(elf, rt, g_movie.native_state, g_movie.native_count, 1);
        std::cerr << "movie: decoder startup Pause state-only -> state=1 paused=0 call="
                  << g_movie.pause_calls << " cont=1 mode=" << pause_mode << "\n";
        return 0;
    }

    if (g_movie.native_state == 0) {
        // Native Pause() sends the player pause command and sets m_State to 1.
        g_movie.native_state = 1;
        g_movie.paused = true;
        g_movie.paused_ms = rt.millisecondsSinceStart();
        hostAudioPauseMovie(true);
        if (pause_mode == "auto-resume") g_movie.auto_resume_ms = g_movie.paused_ms + 500;
    } else {
        // Calling Pause() again resumes playback and sets m_State back to 0.
        g_movie.native_state = 0;
        if (g_movie.paused_ms) {
            uint32_t now = rt.millisecondsSinceStart();
            g_movie.start_ms += now - g_movie.paused_ms;
        }
        g_movie.paused = false;
        g_movie.paused_ms = 0;
        g_movie.auto_resume_ms = 0;
        hostAudioPauseMovie(false);
    }
    writeMovieGlobals(elf, rt, g_movie.native_state, g_movie.native_count, g_movie.paused ? 0 : 1);
    std::cerr << "movie: decoder Pause toggle -> state=" << g_movie.native_state
              << " paused=" << (g_movie.paused ? 1 : 0)
              << " call=" << g_movie.pause_calls << " cont=" << (g_movie.paused ? 0 : 1)
              << " mode=" << pause_mode << "\n";
    return 0;
}

uint32_t moviePlayerToggleHostDecoder(Runtime &rt) {
    // Native Toggle() only changes arbitrary player properties; it does not
    // toggle MoviePlayer::m_State. Preserve that behavior rather than using it
    // as a play/pause shortcut.
    if (rt.options().trace_hostcalls)
        std::cerr << "movie: decoder Toggle prop=" << rt.r(0) << " wanted=" << rt.r(1) << " -> 0\n";
    return 0;
}

uint32_t moviePlayerSetAlphaHostDecoder(Runtime &rt, const ElfLoader &elf) {
    std::lock_guard<std::mutex> lock(g_movie.mu);
    g_movie.alpha = std::min<uint32_t>(255, rt.r(0));
    writeMovieAlphaGlobals(elf, rt, g_movie.alpha);
    return 0;
}

bool moviePlayerCopyFrame(Runtime &rt, MovieFrameCopy &out) {
    FfmpegPipeDecoder *decoder = nullptr;
    uint64_t wanted = 0;
    {
        std::unique_lock<std::mutex> lock(g_movie.mu);
        if (!g_movie.playing || !g_movie.decoder_available || !g_movie.decoder) return false;

        // Rhythmos calls MoviePlayer::Play() and then immediately calls
        // MoviePlayer::Pause() during stage initialization.  On the Caanoo,
        // the hardware video plane still shows the current decoded frame while
        // the player is paused.  The previous host decoder suppressed all
        // frames while paused, which made the game show a black hardware-plane
        // replacement and also left the stage visually unsynchronised.
        uint32_t now = rt.millisecondsSinceStart();
        if (g_movie.paused && g_movie.auto_resume_ms && now >= g_movie.auto_resume_ms) {
            g_movie.paused = false;
            g_movie.native_state = 0;
            hostAudioPauseMovie(false);
            if (g_movie.paused_ms) g_movie.start_ms += now - g_movie.paused_ms;
            g_movie.paused_ms = 0;
            g_movie.auto_resume_ms = 0;
            writeMovieGlobalsCached(rt, g_movie.native_state, g_movie.native_count, 1);
            std::cerr << "movie: decoder auto-resume -> state=0 paused=0 cont=1\n";
        }
        uint32_t ref = (g_movie.paused && g_movie.paused_ms != 0) ? g_movie.paused_ms : now;
        uint32_t elapsed = ref >= g_movie.start_ms ? (ref - g_movie.start_ms) : 0;
        double fps = g_movie.decoder->fps();
        wanted = (uint64_t)((double)elapsed * fps / 1000.0);
        decoder = g_movie.decoder.get();
    }
    bool ok = decoder->copyFrame(wanted, out);
    if (ok) {
        std::lock_guard<std::mutex> lock(g_movie.mu);
        if (!g_movie.first_frame_logged) {
            g_movie.first_frame_logged = true;
            std::cerr << "movie: first decoded frame available wanted=" << wanted
                      << " state=" << g_movie.native_state
                      << " paused=" << (g_movie.paused ? 1 : 0)
                      << " cont=" << ((g_movie.playing && !g_movie.paused) ? 1 : 0)
                      << " source=" << g_movie.source_file << "\n";
        }
    }
    return ok;
}

void moviePlayerShutdownDecoder() {
    std::lock_guard<std::mutex> lock(g_movie.mu);
    if (g_movie.decoder) g_movie.decoder->stop();
}

} // namespace caanoo
