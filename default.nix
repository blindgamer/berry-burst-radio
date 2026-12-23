# Berry Burst Radio for Linux, as a Nix package:
#   nix-build                         (result/bin/berry-burst-radio)
#   nix profile add -f . (or: nix profile install --impure --expr 'import ./default.nix {}')
# The package itself is in package.nix (Sona Community uses that file).
{ pkgs ? import <nixpkgs> {} }:
pkgs.callPackage ./package.nix { }
