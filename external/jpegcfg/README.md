# libjpeg-turbo build configuration

    jconfig.h      what upstream's CMake would generate for this toolchain
    jconfigint.h   internal build configuration
    jversion.h     version strings

Upstream CMake generates these files from `.in` templates. The castlemist
[build](../../cmake/Externals.cmake) compiles the library sources directly
and puts this directory first on the libjpeg-turbo include path.

The repository [includes these configuration files](../README.md).
Regenerate them only if an update to `external/libjpeg-turbo-*` changes
the required configuration.
