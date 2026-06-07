# Building

## Qt6 embedded SDL2 frontend

The top-level project is a qmake project.  From the source root:

```sh
/usr/lib/qt6/bin/qmake
make
```

or, if `qmake` resolves to Qt6 on your system:

```sh
qmake
make
```

This builds `build/caanoo-layer-qt`, the **GPH Caanoo/WIZ** front end, embedding the emulator core in-process.  The render area is a Qt-owned native widget wrapped by the SDL2 backend with `SDL_CreateWindowFrom()`.

The front end is a game library: point it at a folder whose subfolders each contain a game's `.gpe` and a PNG icon (File > Open Game Folder, or pass the folder on the command line) and it shows them in an icon-grid gallery; double-click to play.  A single `.gpe` can still be launched via File > Open Single GPE or by passing it as an argument.

## AppImage

```sh
packaging/build-appimage.sh
```

This builds the Qt front end, lays out an AppDir (bundling the dlopened SDL 1.2 / EGL / GLES libraries under `usr/bin/third_party/build/lib`), and runs `linuxdeploy --plugin qt` to produce `GPH_Caanoo_WIZ-<arch>.AppImage`.  The first run downloads the `linuxdeploy` tools (set `LINUXDEPLOY` / `LINUXDEPLOY_QT` to use local copies).

Because the bundled Qt has no working Wayland platform plugin, launch the AppImage through the generated `run-gph-caanoo-wiz.sh`, which forces `QT_QPA_PLATFORM=xcb`.  (The AppImage also sets this itself via an apprun hook.)

## SDL2/sdl12-compat command-line backend

The old top-level hand-written Makefile has intentionally been moved to `Makefile.sdl2` so qmake can generate a normal `Makefile` without conflicting with it:

```sh
make -f Makefile.sdl2
```

## Native SDL 1.2 EGLport backend

The isolated native SDL 1.2 build remains separate:

```sh
make -f Makefile.sdl12 PLATFORM=x11
make -f Makefile.sdl12 PLATFORM=gcw0
```
