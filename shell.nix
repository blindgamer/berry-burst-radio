# Development shell for the Linux version: run nix-shell here (uses the system's nixpkgs).
{ pkgs ? import <nixpkgs> {} }:
pkgs.mkShell {
  nativeBuildInputs = with pkgs; [ pkg-config gnumake gcc python3 ];
  buildInputs = with pkgs; [ gtk3 at-spi2-core curl ffmpeg-headless libpulseaudio speechd ];
}
