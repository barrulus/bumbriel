{
  pkgs,
  umbriel,
}:
pkgs.mkShell {
  inputsFrom = [ umbriel ];

  # glibc rejects _FORTIFY_SOURCE at the debug profile's -O0, and werror
  # promotes that diagnostic to a build failure.
  hardeningDisable = [
    "fortify"
    "fortify3"
  ];

  nativeBuildInputs = with pkgs; [
    # The completion test drives `complete` and `compgen`, which stdenv's bash leaves out.
    bashInteractive
    just
    lefthook
    actionlint
    shellcheck
    ccache
    meson
    ninja
    pkg-config
    wayland-scanner
    dbus
    dinit
    llvmPackages_22.clang-tools
    llvmPackages_22.libclang
    gnugrep
    ripgrep
    gnused
    findutils
    gdb
    grim
    jq
    foot
    python3
    nodejs
    imagemagick
    procps
    util-linux # setsid for the harness; flock for the isolated glass-session launcher.
    xwayland
    wl-clipboard
  ];

  # CI must find the locked Mesa driver on non-NixOS runners as well. The CI
  # entry point opts into it; ordinary development keeps the host GPU drivers.
  UMBRIEL_CI_EGL_VENDOR = "${pkgs.mesa}/share/glvnd/egl_vendor.d/50_mesa.json";

  shellHook = ''
    echo " Umbriel dev-shell | 'just --list' to see available tasks"
  '';
}
