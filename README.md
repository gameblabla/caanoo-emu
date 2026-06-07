# Caanoo/WIZ emulator

This was my attempt at making an emulator for Caanoo, leveraging Firebird's JIT for the ARMv5 to ARMv7/8/x86_64 engine.
It was able to boot into a few Caanoo games and was using its own GLES1 to Vulkan translation layer.

However it appears that someone else beat me to it :
https://github.com/zdiemer/magiceyes

So i have decided to release it as is.
This was also Linux-only, whereas he seems to target Windows.