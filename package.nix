# Berry Burst Radio for Linux, written like a nixpkgs package.
# Sona Community builds it with pkgs.callPackage ./package.nix { }.
# default.nix calls this file, so nix-build and nix profile add -f . still work.
{ lib, stdenv, pkg-config, gnumake, wrapGAppsHook3
, gtk3, at-spi2-core, curl, ffmpeg-headless, libpulseaudio, speechd }:

stdenv.mkDerivation {
  pname = "berry-burst-radio";
  version = "1.0.0";
  src = lib.cleanSourceWith {
    src = ./.;
    filter = path: type:
      let rel = lib.removePrefix (toString ./. + "/") (toString path);
      in !(lib.hasPrefix "build" rel) && !(lib.hasPrefix "result" rel) && rel != ".git";
  };
  nativeBuildInputs = [ pkg-config gnumake wrapGAppsHook3 ];
  buildInputs = [ gtk3 at-spi2-core curl ffmpeg-headless libpulseaudio speechd ];
  enableParallelBuilding = true;
  buildPhase = ''
    runHook preBuild
    make -j$NIX_BUILD_CORES linux linux-cli
    runHook postBuild
  '';
  installPhase = ''
    runHook preInstall
    install -Dm755 build/linux/berry-burst-radio $out/bin/berry-burst-radio
    install -Dm755 build/linux/wdcli $out/libexec/berry-burst-radio/wdcli
    install -Dm644 linux/berry-burst-radio.desktop $out/share/applications/berry-burst-radio.desktop
    for s in 16 24 32 48 64 128 256; do
      install -Dm644 linux/icons/$s.png $out/share/icons/hicolor/''${s}x''${s}/apps/berry-burst-radio.png
    done
    install -Dm644 linux/ReadMe.txt $out/share/doc/berry-burst-radio/ReadMe.txt
    runHook postInstall
  '';
  meta = {
    description = "Live radio from all over the world, with the sound of real radios; accessible with Linda and Orca";
    homepage = "https://github.com/blindgamer/berry-burst-radio";
    license = lib.licenses.gpl3Plus;
    mainProgram = "berry-burst-radio";
    platforms = lib.platforms.linux;
  };
}
