{ pkgs, umbriel }:
let
  # 0.13's exporter waits for CPU statistics only; GPU statistics are built on
  # a different worker and can still be empty when -g reads them.
  exporter = pkgs.tracy.overrideAttrs (old: {
    pname = "umbriel-tracy-exporter";
    postPatch = (old.postPatch or "") + ''
      substituteInPlace csvexport/src/csvexport.cpp \
        --replace-fail 'while (!worker.AreSourceLocationZonesReady())' \
          'while (!worker.AreSourceLocationZonesReady() || (args.show_gpu && !worker.AreGpuSourceLocationZonesReady()))'
      substituteInPlace csvexport/src/csvexport.cpp \
        --replace-fail 'auto& gpu_slz = worker.GetGpuSourceLocationZones();' \
          'fprintf(stderr, "GPU contexts: %zu; zones: %llu\n", worker.GetGpuData().size(), (unsigned long long)worker.GetGpuZoneCount()); auto& gpu_slz = worker.GetGpuSourceLocationZones();'
    '';
    postConfigure = ''
      cmake -B csvexport/build -S csvexport $cmakeFlags
    '';
    postBuild = ''
      ninja -C csvexport/build -j$NIX_BUILD_CORES
    '';
    installPhase = ''
      runHook preInstall
      install -D -m 0555 csvexport/build/tracy-csvexport $out/bin/tracy-csvexport-profile
      runHook postInstall
    '';
    postInstall = "";
  });
  # Use the same source for the capture tools and the enabled on-demand client.
  client = pkgs.stdenv.mkDerivation {
    pname = "umbriel-tracy-client";
    inherit (pkgs.tracy) version src;
    nativeBuildInputs = [
      pkgs.cmake
      pkgs.ninja
    ];
    cmakeFlags = [
      "-DTRACY_ENABLE=ON"
      "-DTRACY_ON_DEMAND=ON"
      "-DTRACY_STATIC=ON"
    ];
    postInstall = ''
      mkdir -p $out/lib/pkgconfig
      cat > $out/lib/pkgconfig/tracy.pc <<EOF
      Name: tracy
      Description: Enabled on-demand Tracy client for Umbriel
      Version: ${pkgs.tracy.version}
      Libs: -L$out/lib -lTracyClient -lstdc++ -lpthread -ldl
      Cflags: -I$out/include/tracy
      EOF
    '';
  };
in
pkgs.mkShell {
  inputsFrom = [ (pkgs.callPackage ./devshell.nix { inherit umbriel; }) ];
  packages = [
    client
    pkgs.tracy
    exporter
  ];
}
