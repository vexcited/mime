self:
{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.programs.mime;
in
{
  options.programs.mime = {
    enable = lib.mkEnableOption "Mime";
    package = lib.mkOption {
      type = lib.types.package;
      default = self.packages.${pkgs.stdenv.hostPlatform.system}.default;
      defaultText = lib.literalExpression "mime.packages.\${system}.default";
      description = "Mime build to use.";
    };
  };

  config = lib.mkIf cfg.enable {
    environment.systemPackages = [ cfg.package ];
    hardware.graphics.enable = true;

    systemd.services.mimed = {
      description = "Mime hardware and lifecycle daemon";
      documentation = [ "https://mime.vexcited.com/docs/" ];
      after = [
        "local-fs.target"
        "systemd-user-sessions.service"
      ];
      wantedBy = [ "multi-user.target" ];
      serviceConfig = {
        Type = "notify";
        ExecStart = "${lib.getExe' cfg.package "mimed"}";
        RuntimeDirectory = "mimed";
        RuntimeDirectoryMode = "0755";
        StateDirectory = "mimed";
        StateDirectoryMode = "0700";
        Restart = "on-failure";
        RestartSec = "2s";
        TimeoutStopSec = "60s";
      };
    };
  };
}
