{
  inputs.esp.url = "github:mirrexagon/nixpkgs-esp-dev";

  outputs = { esp, ... }: {
    devShells = builtins.mapAttrs (_: shells: {
      default = shells.default.overrideAttrs (old: {
        shellHook = (old.shellHook or "") + ''
          export IDF_TARGET=esp32s3
          export IDF_TOOLS_PATH="$PWD/.local/esp"
          export XDG_CACHE_HOME="$PWD/.local/cache"
          export CCACHE_DIR="$XDG_CACHE_HOME/ccache"
          export HISTFILE="$PWD/.local/history"
          export PYTHONNOUSERSITE=1
          mkdir -p "$IDF_TOOLS_PATH" "$XDG_CACHE_HOME"
        '';
      });
    }) esp.devShells;
  };
}
