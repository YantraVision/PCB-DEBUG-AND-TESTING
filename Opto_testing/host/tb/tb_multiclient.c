/*
 * Multi-client behavior test. Automated PASS/FAIL checks for the 3
 * things previously only ever eyeballed by a human watching 3 terminals
 * at once (phase3_session_context.md section 37's FLOWS.md gap list):
 *
 *   1. MAX_CLIENTS is actually enforced -- every real slot gets serviced,
 *      one more connection past the limit gets rejected.
 *   2. Round-robin dispatch doesn't starve any one client when several
 *      have requests pending at once.
 *   3. A malformed frame is discarded and the connection resyncs, rather
 *      than wedging or disconnecting.
 *
 * Usage: tb_multiclient [socket_path]
 */
/* Needed before any system header -- glibc hides usleep() under
 * -std=c99 without this. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include <time.h>
#include "app_client.h"

#define DEFAULT_SOCKET_PATH "/tmp/triggerboard_broker.sock"

/* Must match app_server.c's own MAX_CLIENTS -- that constant is private
 * (static array size) there, so it's re-stated here. */
#define EXPECTED_MAX_CLIENTS 16

#define FAIRNESS_CLIENTS 4
#define FAIRNESS_DURATION_SEC 5

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; printf("  [PASS] %s\n", msg); } \
    else      { g_fail++; printf("  [FAIL] %s\n", msg); } \
} while (0)

/* Connects EXPECTED_MAX_CLIENTS clients and confirms every one is really
 * serviced (not just that connect() didn't fail), then confirms one more
 * gets rejected. The broker accept()s the extra connection and closes it
 * right away -- so the rejection shows up on the first real request, not
 * on connect() itself. */
static void test_max_clients(const char *socket_path)
{
    int fds[EXPECTED_MAX_CLIENTS];
    int i, connected_count = 0, serviced_count = 0;
    int extra_fd;

    printf("Test: MAX_CLIENTS (%d) accepted and serviced, one more rejected\n", EXPECTED_MAX_CLIENTS);

    for (i = 0; i < EXPECTED_MAX_CLIENTS; i++) {
        fds[i] = app_client_connect(socket_path);
        if (fds[i] >= 0) connected_count++;
    }
    CHECK(connected_count == EXPECTED_MAX_CLIENTS, "all expected slots connect");

    for (i = 0; i < EXPECTED_MAX_CLIENTS; i++) {
        ErrorStatus status;
        uint8_t app_err = 0;
        if (fds[i] < 0) continue;
        if (app_client_read_error_status(fds[i], &status, &app_err) == APP_CLIENT_OK) serviced_count++;
    }
    /* Vacuously true if connected_count is 0 -- guard against that so a
     * total connect failure can't also read as "serviced OK". */
    CHECK(connected_count > 0 && serviced_count == connected_count,
          "all connected slots get a real status reply");

    extra_fd = app_client_connect(socket_path);
    if (extra_fd < 0) {
        CHECK(1, "connection beyond MAX_CLIENTS rejected at connect()");
    } else {
        ErrorStatus status;
        uint8_t app_err = 0;
        AppClientStatus st = app_client_read_error_status(extra_fd, &status, &app_err);
        CHECK(st != APP_CLIENT_OK, "connection beyond MAX_CLIENTS rejected (no real reply)");
        app_client_close(extra_fd);
    }

    for (i = 0; i < EXPECTED_MAX_CLIENTS; i++) {
        if (fds[i] >= 0) app_client_close(fds[i]);
    }
}

/* Forked so each client can hammer the broker with its own blocking
 * request/reply loop truly concurrently with the others -- a single
 * process can't do that since app_client's calls block for one reply
 * each. Reports its final count back to the parent over a pipe. */
static void fairness_child(int fd, int write_fd)
{
    unsigned count = 0;
    time_t start = time(NULL);
    ssize_t wr;

    while (time(NULL) - start < FAIRNESS_DURATION_SEC) {
        ErrorStatus status;
        uint8_t app_err = 0;
        if (app_client_read_error_status(fd, &status, &app_err) == APP_CLIENT_OK) count++;
    }

    /* Best-effort -- if this write fails, the parent's read() below comes
     * up short and just treats this client as 0 replies. */
    wr = write(write_fd, &count, sizeof(count));
    (void)wr;
    close(write_fd);
    app_client_close(fd);
    _exit(0);
}

/* No client should be starved -- round-robin means every client with a
 * pending request gets serviced within one sweep of the others, so
 * reply counts across an equal time window should stay close, not have
 * one client at several times another. */
static void test_round_robin_fairness(const char *socket_path)
{
    int pipes[FAIRNESS_CLIENTS][2];
    pid_t pids[FAIRNESS_CLIENTS];
    unsigned counts[FAIRNESS_CLIENTS];
    unsigned min_c, max_c;
    int i, setup_ok = 1;

    printf("Test: round-robin fairness across %d concurrent clients (%ds)\n",
           FAIRNESS_CLIENTS, FAIRNESS_DURATION_SEC);

    for (i = 0; i < FAIRNESS_CLIENTS; i++) {
        int fd;

        if (pipe(pipes[i]) != 0) { setup_ok = 0; break; }

        fd = app_client_connect(socket_path);
        if (fd < 0) { setup_ok = 0; break; }

        pids[i] = fork();
        if (pids[i] < 0) { setup_ok = 0; break; }
        if (pids[i] == 0) {
            close(pipes[i][0]);
            fairness_child(fd, pipes[i][1]); /* never returns */
        }
        /* Parent needs neither the write end (only the child writes to
         * it) nor its own copy of the client socket (only the child
         * talks on it) -- close both so they don't outlive this function. */
        close(pipes[i][1]);
        close(fd);
    }
    CHECK(setup_ok, "all fairness-test clients connect and fork");
    if (!setup_ok) return;

    min_c = max_c = 0;
    for (i = 0; i < FAIRNESS_CLIENTS; i++) {
        ssize_t n = read(pipes[i][0], &counts[i], sizeof(counts[i]));
        if (n != (ssize_t)sizeof(counts[i])) counts[i] = 0;
        close(pipes[i][0]);
        waitpid(pids[i], NULL, 0);
        printf("  client #%d: %u replies\n", i + 1, counts[i]);
        if (i == 0 || counts[i] < min_c) min_c = counts[i];
        if (i == 0 || counts[i] > max_c) max_c = counts[i];
    }

    CHECK(min_c > 0, "no client was starved (zero replies)");
    CHECK(max_c <= min_c * 3U, "service stayed roughly even (max <= 3x min)");
}

/* Sends bytes with no APP_FRAME_START anywhere in them, then a real
 * request right behind it on the same connection -- app_server.c's
 * try_parse_frame() must discard the garbage one byte at a time and
 * still parse the real frame that follows, not wedge or disconnect. */
static void test_malformed_frame_resync(const char *socket_path)
{
    int fd;
    static const uint8_t garbage[] = { 0x00, 0x11, 0x22, 0x33, 0x44 };
    ErrorStatus status;
    uint8_t app_err = 0;
    AppClientStatus st;

    printf("Test: malformed frame is discarded, connection resyncs\n");

    fd = app_client_connect(socket_path);
    if (fd < 0) { CHECK(0, "connect succeeds"); return; }

    if (write(fd, garbage, sizeof(garbage)) != (ssize_t)sizeof(garbage)) {
        CHECK(0, "garbage bytes sent");
        app_client_close(fd);
        return;
    }
    usleep(100000); /* let the broker discard the garbage before the real frame */

    st = app_client_read_error_status(fd, &status, &app_err);
    CHECK(st == APP_CLIENT_OK, "valid request right after garbage still gets a real reply");

    app_client_close(fd);
}

int main(int argc, char **argv)
{
    const char *socket_path = (argc > 1) ? argv[1] : DEFAULT_SOCKET_PATH;

    printf("=== Multi-client behavior test ===\n\n");

    test_max_clients(socket_path);
    test_round_robin_fairness(socket_path);
    test_malformed_frame_resync(socket_path);

    printf("\n=== Results: %d passed, %d failed ===\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
