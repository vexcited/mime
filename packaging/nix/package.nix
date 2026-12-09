{
  lib,
  stdenv,
  fetchurl,
  autoPatchelfHook,
  wayland,
  libxkbcommon,
  pipewire,
  curl,
  systemdLibs,
  vulkan-loader,
  xdg-utils,
  desktop-file-utils,
}:

stdenv.mkDerivation (finalAttrs: {
  pname = "mime";
  version = "0.2.0";

  src = fetchurl {
    url = "https://github.com/vexcited/mime/releases/download/${finalAttrs.version}/mime-x86_64-linux.tar.gz";
    hash = "sha256-2ZdUqtwkvVt7uPzHUvHrW82+N7XNrdMB8bgaZ/vZsl8=";
  };
  sourceRoot = ".";

  nativeBuildInputs = [ autoPatchelfHook ];

  buildInputs = [
    wayland
    libxkbcommon
    curl
    systemdLibs
    (lib.getLib stdenv.cc.cc)
  ];

  runtimeDependencies = [
    vulkan-loader
    pipewire
  ];

  propagatedUserEnvPkgs = [
    xdg-utils
    desktop-file-utils
  ];

  installPhase = ''
    runHook preInstall
    install -Dm755 mime $out/bin/mime
    install -Dm755 mimed $out/bin/mimed
    install -Dm644 share/applications/com.vexcited.mime.desktop \
      $out/share/applications/com.vexcited.mime.desktop
    install -Dm644 share/icons/hicolor/scalable/apps/com.vexcited.mime.svg \
      $out/share/icons/hicolor/scalable/apps/com.vexcited.mime.svg
    install -Dm644 systemd/mimed.service \
      $out/lib/systemd/system/mimed.service
    substituteInPlace $out/lib/systemd/system/mimed.service \
      --replace-fail "/usr/bin/mimed" "$out/bin/mimed"
    substituteInPlace $out/share/applications/com.vexcited.mime.desktop \
      --replace-fail "Exec=mime " "Exec=$out/bin/mime "
    runHook postInstall
  '';

  meta = {
    description = "Bringing Windows to Linux.";
    homepage = "https://code.vexcited.com/mime/mime";
    platforms = [ "x86_64-linux" ];
    sourceProvenance = [ lib.sourceTypes.binaryNativeCode ];
    mainProgram = "mime";
  };
})
