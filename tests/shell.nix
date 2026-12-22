# Tools for the private-display tests (tests/run-private-display-test.sh).
{ pkgs ? import <nixpkgs> {} }:
pkgs.mkShell {
  nativeBuildInputs = with pkgs; [
    xorg.xvfb dbus at-spi2-core xdotool gobject-introspection
    (python3.withPackages (p: [ p.pygobject3 ]))
  ];
  buildInputs = with pkgs; [ at-spi2-core gtk3 ];
  ATSPI_BUS_LAUNCHER = "${pkgs.at-spi2-core}/libexec/at-spi-bus-launcher";
  DBUS_SESSION_CONF = "${pkgs.dbus}/share/dbus-1/session.conf";
}
