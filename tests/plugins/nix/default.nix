# A small package set with a development shell.
{ pkgs ? import <nixpkgs> { } }:

let
  common = import ./lib/common.nix;
  helpers = import ./helpers { inherit pkgs; };

  version = "1.2.0";

  mkService = name: port:
    pkgs.writeShellScriptBin name ''
      exec ${pkgs.python3}/bin/python -m http.server ${toString port}
    '';
in
rec {
  inherit version;

  api = mkService "api" 8080;

  home = builtins.getEnv "HOME";

  shell = pkgs.mkShell {
    name = "dev-${version}";
    buildInputs = [ pkgs.git api ];
    shellHook = ''
      echo "ready"
    '';
  };

  meta = {
    description = "Example services";
    license = common.licenses.mit;
  };
}
