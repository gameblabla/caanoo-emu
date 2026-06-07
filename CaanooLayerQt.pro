######################################################################
# Caanoo Layer - Qt6 launcher frontend
#
# Build with:
#   qmake && make
# or explicitly:
#   /usr/lib/qt6/bin/qmake CaanooLayerQt.pro && make
#
# The ordinary SDL2 command-line build lives in Makefile.sdl2:
#   make -f Makefile.sdl2
#
# This target links the Caanoo layer runtime into one Qt6 application.  The
# legacy native SDL 1.2 EGLport backend remains a separate Makefile.sdl12 target.
######################################################################

QT += core gui widgets
CONFIG += c++17 thread object_parallel_to_source
TEMPLATE = app
TARGET = caanoo-layer-qt
DESTDIR = build
OBJECTS_DIR = build/obj/qt
MOC_DIR = build/moc/qt
RCC_DIR = build/rcc/qt
UI_DIR = build/ui/qt

DEFINES += _GNU_SOURCE CAANOO_LAYER_NO_MAIN CAANOO_HAVE_SDL2_HEADERS=1 CAANOO_LAYER_COMPAT_BUILD_ID=qt6-gallery-icon-priority-v9
INCLUDEPATH += src/qt src/layer src/firebird third_party/SDL2/include
LIBS += -ldl -lm -pthread -lpng

# CONFIG += object_parallel_to_source mirrors the source tree under OBJECTS_DIR
# (needed because both src/qt/main.cpp and src/layer/main.cpp exist), but the
# generated compile rules do not create those nested directories.  Create them at
# qmake time so a subsequent `make` never fails on a missing object directory.
mkpath($$OBJECTS_DIR/src/qt)
mkpath($$OBJECTS_DIR/src/layer)
mkpath($$OBJECTS_DIR/src/firebird/os)
mkpath($$OBJECTS_DIR/build/rcc/qt)
mkpath($$OBJECTS_DIR/build/moc/qt)
mkpath($$MOC_DIR)
mkpath($$RCC_DIR)

# Build the bundled SDL/GLES runtime libraries before linking.  The Qt
# executable itself links the Caanoo layer sources directly.
unix {
    QMAKE_PRE_LINK += @echo Building refreshed standalone runtime ./build/caanoo-layer && $(MAKE) -f Makefile.sdl2 BUILD_THIRD_PARTY=0 build/caanoo-layer
}

contains(QMAKE_HOST.arch, x86_64) {
    DEFINES += CAANOO_FIREBIRD_JIT=1 CAANOO_FIREBIRD_JIT_BACKEND=\\\"x86_64\\\"
    SOURCES += \
        src/firebird/translate_x86_64.c \
        src/firebird/asmcode_x86_64.S
}

RESOURCES += resources.qrc

SOURCES += \
    src/qt/main.cpp \
    src/qt/MainWindow.cpp \
    src/qt/ControlConfigDialog.cpp \
    src/qt/SettingsDialog.cpp \
    src/qt/EmulatorCore.cpp \
    src/layer/main.cpp \
    src/layer/memory.cpp \
    src/layer/elf_loader.cpp \
    src/layer/runtime.cpp \
    src/layer/hostcalls.cpp \
    src/layer/gles_backend.cpp \
    src/layer/movie_decoder.cpp \
    src/layer/cxx_abi.cpp \
    src/layer/aeabi.cpp \
    src/layer/firebird_compat.cpp \
    src/firebird/arm_interpreter.cpp \
    src/firebird/os/os-linux.c

HEADERS += \
    src/qt/MainWindow.h \
    src/qt/ControlConfigDialog.h \
    src/qt/SettingsDialog.h \
    src/qt/EmulatorCore.h \
    src/layer/caanoo_layer_main.h
