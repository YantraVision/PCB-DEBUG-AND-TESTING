/* Broker daemon -- owns the FTDI/UART link exclusively and exposes it to
 * GUI clients over a Unix domain socket.
 *
 * VID/PID/interface/baud match phase1's production defaults -- same
 * physical board. */

#include <stdio.h>
#include "broker.h"
#include "register_map.h"
#include "app_server.h"
#include "log.h"

#define DEFAULT_VID         0x0403
#define DEFAULT_PID         0x6010
#define DEFAULT_INTERFACE   INTERFACE_B
#define DEFAULT_BAUD        115200

#define DEFAULT_SOCKET_PATH "/tmp/triggerboard_broker.sock"
#define DEFAULT_CONFIG_PATH "config/register_map.cfg"
#define DEFAULT_LOG_PATH    "triggerboard_broker.log"

int main(int argc, char **argv)
{
    Broker broker;
    RegisterMap map;
    const char *socket_path = DEFAULT_SOCKET_PATH;
    const char *config_path = DEFAULT_CONFIG_PATH;
    const char *log_path = DEFAULT_LOG_PATH;
    BrokerStatus st;
    int rc;

    if (argc > 1) socket_path = argv[1];
    if (argc > 2) config_path = argv[2];
    if (argc > 3) log_path = argv[3];

    app_log_open(log_path);

    if (register_map_load(&map, config_path) != 0) {
        DUAL_LOG_ERR("fatal: failed to load register map from %s", config_path);
        app_log_close();
        return 1;
    }
    DUAL_LOG("register map loaded from %s", config_path);

    st = broker_open(&broker, DEFAULT_VID, DEFAULT_PID, DEFAULT_INTERFACE, DEFAULT_BAUD);
    if (st != BROKER_OK) {
        DUAL_LOG_ERR("fatal: broker_open failed: %s", broker_status_str(st));
        app_log_close();
        return 1;
    }
    DUAL_LOG("broker link open, starting app-layer server on %s", socket_path);

    rc = app_server_run(socket_path, &broker, &map);

    broker_close(&broker);
    DUAL_LOG("broker link closed, exiting (rc=%d)", rc);
    app_log_close();

    return (rc == 0) ? 0 : 1;
}
