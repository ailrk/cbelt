{
  description = "A type checker and a minimal base library for C";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      name = "cbelt";
      # the version, in one place: VERSION
      version = nixpkgs.lib.removeSuffix "\n" (builtins.readFile ./VERSION);
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAll = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in
    {
      packages = forAll (pkgs: {
        default = pkgs.clangStdenv.mkDerivation {
          pname = name;
          inherit version;
          src = pkgs.lib.cleanSource ./.;
          nativeBuildInputs = [ pkgs.just pkgs.makeWrapper ];
          buildInputs = [ pkgs.llvmPackages.libclang ];
          buildPhase = ''
            runHook preBuild
            just cc=$CC build
            runHook postBuild
          '';
          doCheck = true;
          checkPhase = "just cc=$CC test";
          installPhase = ''
            install -Dm644 -t $out/include include/*.h include/*.cbelt
            install -Dm644 -t $out/lib dist/libcbelt.a
            install -Dm755 -t $out/bin dist/cbelt
            # it asks clang where the system's headers are
            wrapProgram $out/bin/cbelt --set-default CBELT_CLANG ${pkgs.clang}/bin/clang
          '';
          meta.mainProgram = name;
          meta.license = pkgs.lib.licenses.zlib;
        };
        # the web site: put together only if what it says is true
        web = pkgs.runCommand "${name}-web" { nativeBuildInputs = [ pkgs.python3 pkgs.clang ]; } ''
          cp -r ${./web} web
          python3 web/check.py ${self.packages.${pkgs.stdenv.hostPlatform.system}.default}/bin/cbelt ${./include} clang ${./src/cbelt.c}
          mkdir $out
          cp web/*.html web/*.css $out/
        '';
      });

      devShells = forAll (pkgs: {
        default = pkgs.mkShell.override { stdenv = pkgs.clangStdenv; } {
          buildInputs = [ pkgs.llvmPackages.libclang ];
          # tree-sitter and nodejs: for editor/
          packages = [ pkgs.just pkgs.python3 pkgs.clang-tools pkgs.gdb pkgs.tree-sitter pkgs.nodejs ];
        };
        # the library for the web: just test-web
        web = pkgs.mkShell {
          packages = [ pkgs.just pkgs.emscripten pkgs.nodejs ];
          shellHook = "export EM_CACHE=$PWD/dist/web/cache";
        };
      } // pkgs.lib.optionalAttrs (pkgs.stdenv.hostPlatform.system == "x86_64-linux") {
        # the library for Windows, tried with Wine: just test-windows
        windows = let w = pkgs.pkgsCross.mingw-msvcrt-x86_64; in w.mkShell {
          nativeBuildInputs = [ pkgs.just pkgs.wineWow64Packages.stable ];
          buildInputs = [ w.windows.mcfgthreads w.windows.pthreads ];
          MCF_DLLS = "${w.windows.mcfgthreads}/bin/libmcfgthread-2.dll ${w.windows.pthreads}/bin/libwinpthread-1.dll";
        };
      });
    };
}
