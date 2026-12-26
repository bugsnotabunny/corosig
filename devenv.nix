# https://devenv.sh/
{
  profiles = {
    noCaches.module = {
      cachix.enable = false;
    };

    caches.module = {
      cachix = {
        enable = true;
        pull = [
          "nix-community"
          "devenv"
          "numtide"
        ];
      };
    };

    basic.module = { pkgs, ... }: {
      hardeningDisable = [ "fortify" ];
      packages = with pkgs; [
        llvmPackages_latest.bintools
        xmake
        ninja
        cmake
      ];
    };

    gcc = {
      extends = [ "basic" ];
      module = { pkgs, ... }: {
        packages = with pkgs; [
          gcc_latest
        ];
      };
    };

    clang = {
      extends = [ "basic" ];
      module = { pkgs, ... }: {
        packages = with pkgs; [
          llvmPackages_latest.libcxxClang
          llvmPackages_latest.compiler-rt
        ];
      };
    };

    codestyle = {
      extends = [ "clang" ];
      module = { pkgs, ... }: {
        packages = with pkgs; [
          llvmPackages_latest.clang-tools
          doxygen
          hugo
          go
          uv
          (callPackage ./nix/doxybook2.nix { })
        ];
      };
    };

    debuggers.module = { pkgs, ... }: {
      packages = with pkgs; [
        gdb
        llvmPackages_latest.lldb
      ];
    };

    coverage.module = { pkgs, ... }: {
      packages = with pkgs; [
        grcov
      ];
    };

    dev = {
      extends = [
        "caches"
        "gcc"
        "clang"
        "codestyle"
        "debuggers"
        "coverage"
      ];
    };
  };
}
