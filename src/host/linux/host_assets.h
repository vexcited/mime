#ifndef MIME_HOST_LINUX_ASSETS_H
#define MIME_HOST_LINUX_ASSETS_H

#include "../mime_cli.h"

void mime_host_assets_sync(const MimePaths *paths);
void mime_host_assets_watch_start(const MimePaths *paths);
void mime_host_assets_watch_stop(void);
void mime_ui_cursor_theme_changed(const char *theme, int size);

#endif
