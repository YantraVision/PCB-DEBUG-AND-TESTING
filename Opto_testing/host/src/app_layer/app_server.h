#ifndef APP_SERVER_H
#define APP_SERVER_H

#include "broker.h"
#include "register_map.h"

/* Runs the Unix socket server until a fatal error or SIGINT/SIGTERM.
 * Accepts multiple clients, round-robins requests, dispatches each to
 * register_api.c/broker.c. Returns 0 on clean shutdown, -1 on setup error. */
int app_server_run(const char *socket_path, Broker *broker, const RegisterMap *map);

#endif
