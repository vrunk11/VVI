{
  description = "VVI (Nix flake)";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
    flake-utils.url = "github:numtide/flake-utils";
  };

  outputs = { self, nixpkgs, flake-utils }:
    flake-utils.lib.eachDefaultSystem (system:
      let
        pkgs = import nixpkgs { inherit system; };
        commit = self.shortRev or self.dirtyShortRev or "unknown";
      in
      {
        packages.default = pkgs.stdenv.mkDerivation {
          pname = "vvi";
          version = "0.1.0";
          src = ./.;

          nativeBuildInputs = with pkgs; [ cmake ninja pkg-config ];
          buildInputs = with pkgs; [ ffmpeg ];

          cmakeFlags = [ "-DVVI_COMMIT=${commit}" ];
        };

        devShells.default = pkgs.mkShell {
          packages = with pkgs; [ cmake ninja pkg-config ffmpeg ccache ];
        };
      }
    );
}
