# programs.moonchild.enable = true: moonchild, its bar, and everything
# its keys and menus run, with the lock screen's pam and the session for
# display managers. like programs.sway. the packages are built with the
# system's own nixpkgs
{ moonchild, ivory }:
{
  config,
  lib,
  pkgs,
  ...
}:
let
  cfg = config.programs.moonchild;
  version = src: "0.1-${src.shortRev or src.dirtyShortRev or "dirty"}";
in
{
  options.programs.moonchild = {
    enable = lib.mkEnableOption "moonchild, a suckless scrolling Wayland compositor";

    package = lib.mkOption {
      type = lib.types.package;
      default = pkgs.callPackage "${moonchild}/package.nix" { version = version moonchild; };
      defaultText = lib.literalMD "moonchild, from this flake";
      description = "The moonchild package.";
    };

    extraPackages = lib.mkOption {
      type = lib.types.listOf lib.types.package;
      default = [
        (pkgs.callPackage "${ivory}/package.nix" { version = version ivory; })
      ]
      ++ (with pkgs; [
        foot
        fuzzel
        waylock
        swayidle
        wlsunset
        wl-clipboard
        cliphist
        grim
        slurp
        brightnessctl
        wireplumber
      ]);
      defaultText = lib.literalMD "ivory, and what config.h and ivory-menu run";
      description = ''
        What moonchild's keys, startup and menus run, found on PATH:
        its bar (ivory), the terminal, launcher, lock screen, idle and
        night-light daemons, clipboard, screenshots, brightness and
        volume. Change config.h, change this.
      '';
    };
  };

  config = lib.mkIf cfg.enable {
    environment.systemPackages = [ cfg.package ] ++ cfg.extraPackages;
    services.displayManager.sessionPackages = [ cfg.package ];
    # waylock checks the password through pam
    security.pam.services.waylock = { };
    # suspend, reboot and the rest, from the power menu
    security.polkit.enable = true;
    hardware.graphics.enable = lib.mkDefault true;
    # the bar's and the terminal's monospace
    fonts.packages = [ pkgs.dejavu_fonts ];
  };
}
