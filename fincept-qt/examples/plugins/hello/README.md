# Hello: a sample Fincept Terminal plugin

A plugin is a Qt plugin library. It depends on Qt and the two headers in
`src/plugin_api/`; `PluginApi.h` documents the interface and the metadata, and
`HostServices.h` what the terminal offers. It links to no terminal code.

## Build

    cmake -S . -B build -DCMAKE_PREFIX_PATH=<Qt> -DCMAKE_BUILD_TYPE=Release
    cmake --build build

Use the same compiler family as the terminal and a Qt that is not newer (by
major.minor) than the terminal's.

## Install

1. Copy the library into the `plugins` folder of the terminal's data folder
   (Settings > Plugins shows the path). Links are refused.
2. In Settings > Plugins, press Enable and confirm. The approval holds the file's
   SHA-256: a rebuilt file has to be enabled again.
3. Restart the terminal.

`--no-plugins` (or `FINCEPT_NO_PLUGINS=1`) starts without any.

## Trust

A plugin runs inside the terminal with all of its rights, including access to
broker credentials. The API keeps a plugin independent of the terminal's
internals; it does not confine it. Enable only code you trust.
