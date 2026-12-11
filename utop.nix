with import <nixpkgs> {};
let
  version = lib.removeSuffix "\n" (builtins.readFile ./VERSION);
in
stdenv.mkDerivation {
  name = "utop-${version}";
  inherit version;

  src = ./.;

  nativeBuildInputs = [
    ed
  ];
  buildInputs = [
    ncurses
  ];

  configurePhase = ''
    ./configure
  '';

  buildPhase = ''
    make
  '';

  installPhase = ''
    make PREFIX=$out install
  '';
}
