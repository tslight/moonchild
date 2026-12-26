# moonchild for nix: nix build, or the NixOS module (module.nix), which
# also installs what config.h runs: ivory, foot, fuzzel, swayidle...
{
  lib,
  stdenv,
  pkg-config,
  wayland-scanner,
  wayland-protocols,
  wlroots_0_20,
  wayland,
  libxkbcommon,
  libinput,
  pixman,
  version ? "git",
}:

stdenv.mkDerivation {
  pname = "moonchild";
  inherit version;

  # the source, not the gifs
  src = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./Makefile
      ./config.h
      ./moonchild.c
      ./moonchild.1
      ./moonchild.desktop
      ./protocols
      ./LICENSE
    ];
  };

  strictDeps = true;
  nativeBuildInputs = [
    pkg-config
    wayland-scanner
  ];
  buildInputs = [
    wlroots_0_20
    wayland
    wayland-protocols
    libxkbcommon
    libinput
    pixman
  ];

  makeFlags = [ "PREFIX=$(out)" ];

  # for display managers: services.displayManager.sessionPackages
  passthru.providedSessions = [ "moonchild" ];

  meta = {
    description = "Suckless scrolling Wayland compositor";
    homepage = "https://github.com/tslight/moonchild";
    license = lib.licenses.isc;
    platforms = lib.platforms.linux;
    mainProgram = "moonchild";
  };
}
