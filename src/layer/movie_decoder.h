#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace caanoo {
class Runtime;
class ElfLoader;

struct MovieFrameCopy {
    int width = 0;
    int height = 0;
    double fps = 0.0;
    std::vector<uint8_t> rgb565;
};

void moviePlayerInitHostDecoder(Runtime &rt, const ElfLoader &elf);
uint32_t moviePlayerPlayHostDecoder(Runtime &rt, const ElfLoader &elf);
uint32_t moviePlayerStopHostDecoder(Runtime &rt, const ElfLoader &elf);
uint32_t moviePlayerCloseHostDecoder(Runtime &rt, const ElfLoader &elf);
uint32_t moviePlayerPauseHostDecoder(Runtime &rt, const ElfLoader &elf);
uint32_t moviePlayerToggleHostDecoder(Runtime &rt);
uint32_t moviePlayerSetAlphaHostDecoder(Runtime &rt, const ElfLoader &elf);

bool moviePlayerCopyFrame(Runtime &rt, MovieFrameCopy &out);
void moviePlayerShutdownDecoder();

} // namespace caanoo
