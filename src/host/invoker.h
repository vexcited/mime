#ifndef MIME_INVOKER_H
#define MIME_INVOKER_H

#include <stdbool.h>
#include <sys/types.h>

/* under sudo, takes the environment of the user who ran it, so every path is theirs. */
void mime_invoker_adopt(void);

/* reports the uid and gid of the user who ran sudo. false when not running under sudo. */
bool mime_invoker_ids(uid_t *uid, gid_t *gid);

/* gives up root for the user who ran sudo. true when there is nothing to give up. */
bool mime_invoker_drop(void);

#endif
