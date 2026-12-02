/* net/git.h — минимальный клиент Git (Smart HTTP + TLS/HTTPS + DEFLATE) для proshivkaOS. */
#ifndef NET_GIT_H
#define NET_GIT_H

#include "netcmd.h"

/* Выполнить подкоманду git (clone, init, status, log). */
void git_cmd(const net_out_t *o, int argc, char *argv[]);

#endif
