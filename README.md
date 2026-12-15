# ResOwOlution DLSS Add-on

Adds NVIDIA DLSS to [ResOwOlution](https://github.com/Deftu/ResOwOlution).

Install it next to ResOwOlution, then pick NVIDIA DLSS as the upscaler. Without it, DLSS shows up
greyed out in the menu.

DLSS needs an NVIDIA RTX graphics card, 64-bit Windows and a Vulkan renderer. ResOwOlution
downloads NVIDIA's DLSS runtime the first time you pick it, then asks for a restart.

## Building

You need Windows, CMake 3.24 or newer, Visual Studio with the C++ workload, and Git.

```sh
./gradlew build
```

The first build fetches the NVIDIA DLSS SDK into `native/build/sdk`. Each build also downloads the
plugin header from a pinned ResOwOlution commit and checks its hash. The jar ends up in `build/libs`.

To build against a local ResOwOlution checkout instead of downloading the header:

```sh
./gradlew build -PpluginHeader=../ResOwOlution/native/include/resowolution_provider_plugin.h
```

## License

All rights reserved. See [LICENSE.md](LICENSE.md). The source is public so you can read and build it. This add-on is separate from ResOwOlution
because the NVIDIA DLSS SDK license doesn't allow the SDK to be used under an open source license.
