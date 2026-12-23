/*
 ============================================================================
 Name        : hev-main.c
 Author      : hev <git@hev.cc>
 Copyright   : Copyright (c) 2017 - 2026 hev
 Description : Main
 ============================================================================
 */

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <string.h>

#include <hev-sys.h>
#include <hev-socks5-misc.h>
#include <hev-task-system.h>

#ifndef _WIN32
#include <sys/resource.h>
#endif

#include "hev-compat.h"
#include "hev-logger.h"
#include "hev-fsh-config.h"
#include "hev-fsh-server.h"
#include "hev-fsh-client.h"

#include "hev-main.h"

static HevFshBase *instance;

static void
show_help (void)
{
    fprintf (stderr,
             "Common: [-4 | -6] [-k KEY] [-t TIMEOUT] [-l LOG] "
             "[-c TCP_CONGESTION] [-v] [-U]\n"
             "Server: -s [SERVER_ADDR:SERVER_PORT] [-a TOKENS_FILE]\n"
             "Terminal:\n"
             "  Forwarder: -f [-u USER] SERVER_ADDR[:SERVER_PORT/TOKEN]\n"
             "  Connector: SERVER_ADDR[:SERVER_PORT]/TOKEN\n"
             "TCP Port:\n"
             "  Forwarder: -f -p [-w ADDR:PORT,... | -b ADDR:PORT,...] "
             "SERVER_ADDR[:SERVER_PORT/TOKEN]\n"
             "  Connector: -p [LOCAL_ADDR:]LOCAL_PORT:REMOTE_ADDR:REMOTE_PORT "
             "SERVER_ADDR[:SERVER_PORT]/TOKEN\n"
             "             -p REMOTE_ADDR:REMOTE_PORT "
             "SERVER_ADDR[:SERVER_PORT]/TOKEN\n"
             "Socks v5:\n"
             "  Forwarder: -f -x SERVER_ADDR[:SERVER_PORT/TOKEN]\n"
             "  Connector: -x [LOCAL_ADDR:]LOCAL_PORT "
             "SERVER_ADDR[:SERVER_PORT]/TOKEN\n");
    fprintf (stderr, "Version: %u.%u.%u %s\n", MAJOR_VERSION, MINOR_VERSION,
             MICRO_VERSION, COMMIT_ID);
}

static char *
parse_addr (const char *str, const char **addr, const char **port,
            const char **token)
{
    char *b;
    int i = 0, s = 0;

    b = strdup (str);
    if (!b)
        return NULL;

    /* parse state machine */
    for (;;) {
        switch (b[i]) {
        case '\0':
            goto exit;
        case ',':
            b[i] = '\0';
            goto exit;
        case ':':
            if (s != 1 && s != 4 && s != 5 && s != 6)
                goto error;
            if (s == 1) {
                b[i++] = '\0';
                *port = &b[i];
                s = 2;
            } else if (s == 6) {
                b[i++] = '\0';
                *port = &b[i];
                s = 7;
            } else {
                s = 5;
                i++;
            }
            break;
        case '/':
            if (s != 1 && s != 2 && s != 6 && s != 7)
                goto error;
            b[i++] = '\0';
            if (token)
                *token = &b[i];
            break;
        case '[':
            if (s != 0)
                goto error;
            *addr = &b[++i];
            s = 4;
            break;
        case ']':
            if (s != 5)
                goto error;
            b[i++] = '\0';
            s = 6;
            break;
        default:
            if (s == 0) {
                *addr = &b[i++];
                s = 1;
            } else if (s == 4) {
                s = 5;
            } else {
                i++;
            }
            break;
        }
    }

exit:
    return b;

error:
    free (b);
    return NULL;
}

static int
set_addr_list (HevFshConfig *config, const char *str, int action)
{
    const char *addr = NULL;
    const char *port = NULL;
    char iaddr[16] = { 0 };
    int nport;
    char *b;

    b = parse_addr (str, &addr, &port, NULL);
    if (!b || !addr || !port) {
        free (b);
        return -1;
    }

    nport = htons (atoi (port));
    if (inet_pton (AF_INET, addr, &iaddr[12]) == 1) {
        ((uint16_t *)iaddr)[5] = 0xffff;
        hev_fsh_config_addr_list_add (config, 4, &iaddr[12], nport, action);
        hev_fsh_config_addr_list_add (config, 6, iaddr, nport, action);
    } else {
        if (inet_pton (AF_INET6, addr, iaddr) != 1) {
            free (b);
            return -1;
        }
        hev_fsh_config_addr_list_add (config, 6, iaddr, nport, action);
        if (IN6_IS_ADDR_V4MAPPED ((struct in6_addr *)iaddr))
            hev_fsh_config_addr_list_add (config, 4, &iaddr[12], nport, action);
    }

    return 0;
}

static int
parse_set_addr_list (HevFshConfig *config, const char *str, int action)
{
    int s = 0;

    /* parse state machine */
    for (;;) {
        switch (*str) {
        case '\0':
            return 0;
        case ',':
            str++;
            s = 0;
            break;
        default:
            if (s == 0) {
                if (set_addr_list (config, str, action) < 0)
                    return -1;
                s = 1;
            } else {
                str++;
            }
            break;
        }
    }

    return 0;
}

static char *
parse_addr_pair (const char *str, const char *ps[4])
{
    char *b;
    int i = 0, j = 0, s = 0;

    b = strdup (str);
    if (!b)
        return NULL;

    /* parse state machine */
    for (;;) {
        switch (b[i]) {
        case '\0':
            goto exit;
        case ':':
            if (s != 1 && s != 2 && s != 3)
                goto error;
            if (s == 1 || s == 3) {
                b[i++] = '\0';
                if (j < 4)
                    s = 0;
            } else {
                i++;
            }
            break;
        case '[':
            if (s != 0)
                goto error;
            ps[j++] = &b[++i];
            s = 2;
            break;
        case ']':
            if (s != 2)
                goto error;
            b[i++] = '\0';
            s = 3;
            break;
        default:
            if (s == 0) {
                ps[j++] = &b[i++];
                s = 1;
            } else {
                i++;
            }
            break;
        }
    }

exit:
    return b;

error:
    free (b);
    return NULL;
}

static int
parse_set_addr_pair (HevFshConfig *config, const char *str)
{
    const char *ps[4] = { 0 };
    char *b;

    b = parse_addr_pair (str, ps);
    if (!b || !ps[0] || !ps[1]) {
        free (b);
        return -1;
    }

    if (ps[2] && ps[3]) {
        hev_fsh_config_set_local_address (config, ps[0]);
        hev_fsh_config_set_local_port (config, atoi (ps[1]));
        hev_fsh_config_set_remote_address (config, ps[2]);
        hev_fsh_config_set_remote_port (config, atoi (ps[3]));
    } else if (ps[2]) {
        hev_fsh_config_set_local_port (config, atoi (ps[0]));
        hev_fsh_config_set_remote_address (config, ps[1]);
        hev_fsh_config_set_remote_port (config, atoi (ps[2]));
    } else {
        hev_fsh_config_set_remote_address (config, ps[0]);
        hev_fsh_config_set_remote_port (config, atoi (ps[1]));
    }

    return 0;
}

static int
parse_set_addr (HevFshConfig *config, const char *str)
{
    if (!strchr (str, ':')) {
        hev_fsh_config_set_local_port (config, atoi (str));
    } else {
        const char *addr = NULL;
        const char *port = NULL;
        char *b;

        b = parse_addr (str, &addr, &port, NULL);
        if (!b || !addr || !port) {
            free (b);
            return -1;
        }

        hev_fsh_config_set_local_address (config, addr);
        hev_fsh_config_set_local_port (config, atoi (port));
    }

    return 0;
}

static int
parse_server (HevFshConfig *config, const char *sa)
{
    if (sa) {
        const char *addr = NULL;
        const char *port = NULL;

        if (!parse_addr (sa, &addr, &port, NULL))
            return -1;

        hev_fsh_config_set_server_address (config, addr);
        if (port)
            hev_fsh_config_set_server_port (config, port);
    }

    hev_fsh_config_set_mode (config, HEV_FSH_CONFIG_MODE_SERVER);

    return 0;
}

static int
parse_client (HevFshConfig *config, int f, int p, int x, const char *t1,
              const char *t2, const char *w, const char *b, const char *u)
{
    const char *addr = NULL;
    const char *port = NULL;
    const char *token = NULL;
    const char *ap = NULL;
    const char *sa;
    int mode;

    if (!f && (p || x)) {
        ap = t1;
        sa = t2;
    } else {
        sa = t1;
    }

    if (!sa || !parse_addr (sa, &addr, &port, &token))
        return -1;

    hev_fsh_config_set_server_address (config, addr);
    if (port)
        hev_fsh_config_set_server_port (config, port);
    hev_fsh_config_set_token (config, token);

    if (f) {
        if (p) {
            if (w && b)
                return -1;

            if (w) {
                hev_fsh_config_addr_list_add (config, 0, NULL, 0, 0);
                if (parse_set_addr_list (config, w, 1) < 0)
                    return -1;
            } else if (b) {
                hev_fsh_config_addr_list_add (config, 0, NULL, 0, 1);
                if (parse_set_addr_list (config, b, 0) < 0)
                    return -1;
            } else {
                hev_fsh_config_addr_list_add (config, 0, NULL, 0, 1);
            }
            mode = HEV_FSH_CONFIG_MODE_FORWARDER_PORT;
        } else if (x) {
            mode = HEV_FSH_CONFIG_MODE_FORWARDER_SOCK;
        } else {
            hev_fsh_config_set_user (config, u);
            mode = HEV_FSH_CONFIG_MODE_FORWARDER_TERM;
        }
    } else {
        if (!token)
            return -1;

        if (p) {
            if (parse_set_addr_pair (config, ap) < 0)
                return -1;
            mode = HEV_FSH_CONFIG_MODE_CONNECTOR_PORT;
        } else if (x) {
            if (parse_set_addr (config, ap) < 0)
                return -1;
            mode = HEV_FSH_CONFIG_MODE_CONNECTOR_SOCK;
        } else {
            mode = HEV_FSH_CONFIG_MODE_CONNECTOR_TERM;
        }
    }

    hev_fsh_config_set_mode (config, mode);

    return 0;
}

static int
parse_key (HevFshConfig *config, const char *key, int ugly_ktls)
{
#ifdef __linux__
    HevFshConfigKey k;
    int res;
    int fd;

    fd = open (key, O_RDONLY);
    if (fd < 0)
        return -1;

    res = read (fd, &k, sizeof (k));
    if (res != sizeof (k)) {
        close (fd);
        return -1;
    }

    hev_fsh_config_set_key (config, &k, ugly_ktls);
    close (fd);

    return 0;
#else
    return -1;
#endif
}

static int
parse_args (HevFshConfig *config, int argc, char *argv[])
{
    int opt;
    int v = 0;
    int s = 0;
    int f = 0;
    int p = 0;
    int x = 0;
    int U = 0;
    const char *k = NULL;
    const char *l = NULL;
    const char *u = NULL;
    const char *w = NULL;
    const char *b = NULL;
    const char *t1 = NULL;
    const char *t2 = NULL;

    while ((opt = getopt (argc, argv, "46k:t:vsfpxl:u:w:b:a:c:")) != -1) {
        switch (opt) {
        case '4':
            hev_fsh_config_set_ip_type (config, 4);
            break;
        case '6':
            hev_fsh_config_set_ip_type (config, 6);
            break;
        case 'k':
            k = optarg;
            break;
        case 't':
            hev_fsh_config_set_timeout (config, strtoul (optarg, NULL, 10));
            break;
        case 'v':
            v = 1;
            break;
        case 's':
            s = 1;
            break;
        case 'f':
            f = 1;
            break;
        case 'p':
            p = 1;
            break;
        case 'x':
            x = 1;
            break;
        case 'l':
            l = optarg;
            break;
        case 'u':
            u = optarg;
            break;
        case 'w':
            w = optarg;
            break;
        case 'b':
            b = optarg;
            break;
        case 'a':
            hev_fsh_config_set_tokens_file (config, optarg);
            break;
        case 'c':
            hev_fsh_config_set_tcp_cc (config, optarg);
            break;
        case 'U':
            U = 1;
            break;
        default:
            return -1;
        }
    }

    if (optind < argc)
        t1 = argv[optind++];
    if (optind < argc)
        t2 = argv[optind++];

    if (s) {
        if (parse_server (config, t1) < 0)
            return -1;
    } else {
        if (parse_client (config, f, p, x, t1, t2, w, b, u) < 0)
            return -1;
    }

    if (k) {
        if (parse_key (config, k, U) < 0)
            return -1;
    }

    hev_fsh_config_set_log_path (config, l);
    if (v)
        hev_fsh_config_set_log_level (config, HEV_LOGGER_DEBUG);
    else
        hev_fsh_config_set_log_level (config, HEV_LOGGER_INFO);

    return 0;
}

static void
signal_handler (int signum)
{
    if (!instance)
        return;

    switch (signum) {
#ifdef SIGUSR1
    case SIGUSR1:
        hev_fsh_base_reload (instance);
        break;
#endif
    default:
        hev_fsh_base_stop (instance);
    }
}

#ifdef HEV_WIN_NATIVE
/*
 * Windows has no SIGUSR1, a named event "Local\hev-fsh-reload-<pid>" is used
 * instead. Signal it, for example from PowerShell:
 *   [Threading.EventWaitHandle]::OpenExisting(
 *       "Local\hev-fsh-reload-<pid>").Set()
 */
static HANDLE reload_events[2];
static HANDLE reload_thread;

static DWORD WINAPI
reload_thread_handler (LPVOID data)
{
    while (WaitForMultipleObjects (2, reload_events, FALSE, INFINITE) ==
           WAIT_OBJECT_0)
        hev_fsh_base_reload (instance);

    return 0;
}

static void
reload_event_init (void)
{
    char name[64];

    snprintf (name, sizeof (name), "Local\\hev-fsh-reload-%lu",
              GetCurrentProcessId ());
    reload_events[0] = CreateEventA (NULL, FALSE, FALSE, name);
    reload_events[1] = CreateEventA (NULL, TRUE, FALSE, NULL);
    if (reload_events[0] && reload_events[1]) {
        reload_thread =
            CreateThread (NULL, 0, reload_thread_handler, NULL, 0, NULL);
        if (reload_thread)
            return;
    }

    LOG_W ("reload event");
    if (reload_events[0])
        CloseHandle (reload_events[0]);
    if (reload_events[1])
        CloseHandle (reload_events[1]);
    reload_events[0] = NULL;
    reload_events[1] = NULL;
}

static void
reload_event_fini (void)
{
    if (!reload_events[1])
        return;

    SetEvent (reload_events[1]);
    WaitForSingleObject (reload_thread, INFINITE);
    CloseHandle (reload_thread);
    CloseHandle (reload_events[0]);
    CloseHandle (reload_events[1]);
    reload_events[0] = NULL;
    reload_events[1] = NULL;
}
#endif

static void
set_limit_nofile (void)
{
#ifndef _WIN32
    struct rlimit limit = {
        .rlim_cur = 65536,
        .rlim_max = 65536,
    };

    setrlimit (RLIMIT_NOFILE, &limit);
#endif
}

int
main (int argc, char *argv[])
{
    HevFshConfig *config = NULL;
    const char *path;
    int timeout;
    int level;
    int mode;

    if (hev_task_system_init () < 0)
        return -1;

    config = hev_fsh_config_new ();
    if (!config)
        return -1;

    if (parse_args (config, argc, argv) < 0) {
        show_help ();
        return -1;
    }

    set_limit_nofile ();

    mode = hev_fsh_config_get_mode (config);
    path = hev_fsh_config_get_log_path (config);
    level = hev_fsh_config_get_log_level (config);
    timeout = hev_fsh_config_get_timeout (config);
    timeout *= 1000;

    if (hev_logger_init (level, path) < 0)
        return -1;

    hev_socks5_set_connect_timeout (timeout);
    hev_socks5_set_tcp_timeout (timeout);
    hev_socks5_set_udp_timeout (timeout);

#ifdef SIGPIPE
    if (signal (SIGPIPE, SIG_IGN) == SIG_ERR)
        return -1;
#endif
    if (signal (SIGINT, signal_handler) == SIG_ERR)
        return -1;
    if (signal (SIGTERM, signal_handler) == SIG_ERR)
        return -1;
#ifdef SIGUSR1
    if (signal (SIGUSR1, signal_handler) == SIG_ERR)
        return -1;
#endif

    if (HEV_FSH_CONFIG_MODE_SERVER == mode)
        instance = hev_fsh_server_new (config);
    else
        instance = hev_fsh_client_new (config);

    if (!instance)
        return -1;

    hev_fsh_base_start (instance);
#ifdef HEV_WIN_NATIVE
    if (HEV_FSH_CONFIG_MODE_SERVER == mode)
        reload_event_init ();
#endif

    hev_task_system_run ();
#ifdef HEV_WIN_NATIVE
    reload_event_fini ();
#endif

    hev_object_unref (HEV_OBJECT (instance));
    hev_fsh_config_destroy (config);
    hev_task_system_fini ();
    hev_logger_fini ();

    return 0;
}
