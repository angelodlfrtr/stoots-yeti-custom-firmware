{
  description = "Custom firmware for the Stoots Yeti headlamp (PIC12F1501, XC8)";

  inputs = {
    nixpkgs.url = "github:nixos/nixpkgs/nixos-26.05";

    # Nix packaging of Microchip's proprietary toolchain (XC8 compiler and
    # MPLAB X IDE). The installers are fetched from Microchip at build time.
    microchip = {
      url = "github:angelodlfrtr/nix-microchip/xc8";
      inputs.nixpkgs.follows = "nixpkgs";
    };
  };

  outputs =
    {
      self,
      nixpkgs,
      microchip,
    }:
    let
      # Microchip only ships XC8 for x86_64 Linux.
      system = "x86_64-linux";
      pkgs = import nixpkgs {
        inherit system;
        config.allowUnfree = true;
      };
      inherit (pkgs) lib;

      mchp = microchip.packages.${system};

      # Pinned: the flash budget (99.7 % at -O2) depends on this exact release.
      xc8 = mchp.xc8_4_00;

      # MPLAB X 6.30 with XC8 linked in, for flashing with a PICkit.
      mplab = mchp.mplab-xc8;

      # Device Family Pack: XC8 has no built-in device support and refuses to
      # compile without one (-mdfp). Same version as MPLAB X 6.30 ships, so
      # CLI and IDE builds are byte-identical.
      dfp = pkgs.stdenvNoCC.mkDerivation rec {
        pname = "pic12-16f1xxx-dfp";
        version = "1.8.254";

        src = pkgs.fetchurl {
          url = "https://packs.download.microchip.com/Microchip.PIC12-16F1xxx_DFP.${version}.atpack";
          hash = "sha256-avezf6WGkQz4Iby+wlhHCx46P+TduTVc4UBcxuTJNpg=";
        };

        nativeBuildInputs = [ pkgs.unzip ];

        unpackPhase = "unzip -q $src";

        sourceRoot = ".";

        installPhase = ''
          mkdir -p $out
          cp -r edc xc8 Microchip.PIC12-16F1xxx_DFP.pdsc $out/
        '';

        dontFixup = true;

        meta = {
          description = "Microchip PIC12-16F1xxx Device Family Pack";
          homepage = "https://packs.download.microchip.com/";
          license = lib.licenses.unfree;
          platforms = lib.platforms.all;
        };
      };

      toolEnv = {
        XC8 = "${xc8}/bin/xc8-cc";
        DFP = "${dfp}/xc8";
      };

      firmware = pkgs.stdenvNoCC.mkDerivation (
        toolEnv
        // {
          pname = "stoots-yeti-firmware";
          version = self.shortRev or self.dirtyShortRev or "dev";

          src = lib.fileset.toSource {
            root = ./.;
            fileset = lib.fileset.unions [
              ./main.c
              ./calibration.c
              ./build.sh
            ];
          };

          nativeBuildInputs = [ xc8 ];

          # build.sh compiles every variant and fails on any warning or on a
          # variant that no longer fits the chip.
          buildPhase = ''
            runHook preBuild
            bash ./build.sh | tee sizes.txt
            runHook postBuild
          '';

          installPhase = ''
            runHook preInstall
            mkdir -p $out
            cp build/cli/*.hex sizes.txt $out/
            runHook postInstall
          '';

          meta = {
            description = "Custom firmware for the Stoots Yeti headlamp";
            license = lib.licenses.gpl3Plus;
            platforms = [ system ];
          };
        }
      );

      mkShell =
        extra:
        pkgs.mkShellNoCC (
          toolEnv
          // {
            packages = [
              xc8
              pkgs.nixfmt
            ]
            ++ extra;

            shellHook = ''
              echo "XC8 ${xc8.version} + PIC12-16F1xxx DFP ${dfp.version} — run ./build.sh"
            '';
          }
        );
    in
    {
      packages.${system} = {
        default = firmware;
        inherit
          firmware
          dfp
          xc8
          mplab
          ;
      };

      # A clean, warning-free compile that fits the chip is the only test.
      checks.${system}.firmware = firmware;

      devShells.${system} = {
        # Compiler only: enough for ./build.sh and editing.
        default = mkShell [ ];

        # Adds the MPLAB X IDE (mplab_ide) for flashing/IDE builds. Heavy:
        # installs MPLAB X on first use. A PICkit also needs udev rules, see
        # the README.
        ide = mkShell [ mplab ];
      };

      apps.${system}.mplab = {
        type = "app";
        program = "${mplab}/bin/mplab_ide";
        meta.description = "MPLAB X IDE with XC8 ${xc8.version}";
      };

      formatter.${system} = pkgs.nixfmt;
    };
}
