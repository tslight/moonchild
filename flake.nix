{
  description = "moonchild: a suckless scrolling Wayland compositor";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
    ivory = {
      url = "github:tslight/ivory";
      inputs.nixpkgs.follows = "nixpkgs";
    };
  };

  outputs =
    {
      self,
      nixpkgs,
      ivory,
    }:
    let
      systems = [
        "x86_64-linux"
        "aarch64-linux"
      ];
      each = f: nixpkgs.lib.genAttrs systems (s: f nixpkgs.legacyPackages.${s});
    in
    {
      # imports = [ moonchild.nixosModules.default ];
      # programs.moonchild.enable = true;
      nixosModules.default = import ./module.nix {
        moonchild = self;
        inherit ivory;
      };

      overlays.default = final: prev: {
        moonchild = final.callPackage ./package.nix {
          version = "0.1-${self.shortRev or self.dirtyShortRev or "dirty"}";
        };
      };

      packages = each (pkgs: rec {
        moonchild = (pkgs.extend self.overlays.default).moonchild;
        default = moonchild;
      });

      checks = each (pkgs: {
        inherit (self.packages.${pkgs.stdenv.hostPlatform.system}) moonchild;
        # the module, in a VM: logged straight into moonchild, with its bar
        module = pkgs.testers.runNixOSTest {
          name = "moonchild";
          nodes.machine = {
            imports = [ self.nixosModules.default ];
            programs.moonchild.enable = true;
            users.users.alice.isNormalUser = true;
            services.greetd = {
              enable = true;
              settings = {
                initial_session = {
                  user = "alice";
                  command = "moonchild";
                };
                default_session.command = "${pkgs.greetd}/bin/agreety --cmd moonchild";
              };
            };
            virtualisation.qemu.options = [ "-vga none -device virtio-gpu-pci" ];
          };
          testScript = ''
            machine.wait_until_succeeds("pgrep -u alice -x moonchild")
            machine.wait_until_succeeds("pgrep -u alice -x ivory")
          '';
        };
      });

      formatter = each (pkgs: pkgs.nixfmt-tree);
    };
}
