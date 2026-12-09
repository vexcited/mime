#pragma once

#include "mime_host.h"

/*
 * as root, before mime up gives it up: the machine's page file swapped on, sized as windows sizes one it manages,
 * with a process of root left to grow it while the machine runs and delete it once the machine is gone. returns what
 * mime_pagefile_release takes, or -1 when nothing waits.
 */
int mime_pagefile_prepare(const MimePaths *paths);

/* tells the process left by mime_pagefile_prepare whether a machine runs now. */
void mime_pagefile_release(int fd, bool started);
