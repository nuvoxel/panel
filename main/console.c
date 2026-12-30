// FillaPanel — serial console commands on UART0 (the ws43's USB-C #2, 115200).
//
//   info                         the /api/v1/info document
//   wifi                         the panel's Wi-Fi settings (never the password)
//   wifi set <ssid> [password]   join a network (password empty = open network)
//   wifi clear                   forget it
//   token set <token>            admin token for the HTTP API (16-64 chars, NVS)
//   token clear                  remove the NVS token (menuconfig's, if any, applies)
//   hostname <name>|auto         hostname override, or derive it from the machine
//   pair                         pairing state
//   pair accept|forget           pair with the attached machine / drop the pairing
//   pair name <name>             set the attached machine's name by hand
//   pair wifi-ip <a.b.c.d>       set the attached machine's Wi-Fi address by hand
//   reboot [force]               restart the panel (gated unless "force")
//
// Physical access to the console is the authority here, so no token is asked. The
// Wi-Fi password and the token are never echoed. These are the panel's settings;
// nothing here sends anything to the machine.
#include <stdlib.h>
#include "usb_port.h"
#include "usb_printer.h"
#include "usb_scanner.h"
#include "console.h"
#include "fiq_report.h"
#include "sdkconfig.h"

#if CONFIG_FILLA_PANEL_CONSOLE

#include <stdio.h>
#include <string.h>
#include "esp_console.h"
#include "esp_log.h"
#include "cJSON.h"
#include "netcfg.h"
#include "panel_id.h"
#include "panel_wifi.h"
#include "panel_model.h"
#include "webapi.h"
#include "ota.h"
#include "update.h"
#include "crash.h"
#include "gamepad.h"
#include "perf.h"

static int cmd_info(int argc, char **argv)
{
    (void)argc; (void)argv;
    char *s = webapi_info_json();
    cJSON *o = s ? cJSON_Parse(s) : NULL;
    cJSON_free(s);
    char *p = o ? cJSON_Print(o) : NULL;
    printf("%s\n", p ? p : "{}");
    cJSON_free(p);
    cJSON_Delete(o);
    return 0;
}

static void print_wifi(void)
{
    char ssid[33];
    netcfg_wifi_ssid(ssid, sizeof(ssid));
    panel_model_t m;
    panel_model_snapshot(&m);
    if (!panel_wifi_available()) { printf("panel Wi-Fi: not built in\n"); return; }
    if (!ssid[0]) { printf("panel Wi-Fi: not configured\n"); return; }
    printf("panel Wi-Fi: \"%s\", password %s, %s%s\n", ssid, netcfg_wifi_has_password() ? "set" : "none (open)",
           m.wifi_up ? "connected, " : "not connected", m.wifi_up ? m.wifi_ip : "");
}

static int cmd_wifi(int argc, char **argv)
{
    char code[32], msg[112];
    if (argc == 1) { print_wifi(); return 0; }
    if (!strcmp(argv[1], "clear")) {
        if (!panel_wifi_change(NULL, NULL, code, msg, sizeof(msg))) { printf("refused (%s): %s\n", code, msg); return 1; }
        printf("panel Wi-Fi cleared\n");
        return 0;
    }
    if (!strcmp(argv[1], "set") && (argc == 3 || argc == 4)) {
        bool ok = panel_wifi_change(argv[2], argc == 4 ? argv[3] : "", code, msg, sizeof(msg));
        if (argc == 4) memset(argv[3], 0, strlen(argv[3]));
        if (!ok) { printf("refused (%s): %s\n", code, msg); return 1; }
        printf("panel Wi-Fi set to \"%s\"; joining\n", argv[2]);
        return 0;
    }
    printf("usage: wifi | wifi set <ssid> [password] | wifi clear\n");
    return 1;
}

static int cmd_token(int argc, char **argv)
{
    esp_err_t e;
    if (argc == 3 && !strcmp(argv[1], "set")) { e = netcfg_set_token(argv[2]); memset(argv[2], 0, strlen(argv[2])); }
    else if (argc == 2 && !strcmp(argv[1], "clear")) e = netcfg_set_token(NULL);
    else { printf("usage: token set <16-64 chars> | token clear\n"); return 1; }
    printf(e == ESP_OK ? "ok (changes over the network %s)\n" : "failed: %s\n",
           e == ESP_OK ? (netcfg_token_configured() ? "need the token" : "are open, like the Z1") : esp_err_to_name(e));
    return e == ESP_OK ? 0 : 1;
}

static int cmd_hostname(int argc, char **argv)
{
    if (argc != 2) { printf("usage: hostname <a-z0-9-> | hostname auto\n"); return 1; }
    esp_err_t e = netcfg_set_hostname(!strcmp(argv[1], "auto") ? "" : argv[1]);
    if (e != ESP_OK) { printf("invalid hostname\n"); return 1; }
    panel_id_refresh();
    char h[40];
    panel_id_hostname(h, sizeof(h));
    printf("hostname %s (DHCP uses it from the next lease)\n", h);
    return 0;
}

static int cmd_nuvoxel(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "report")) { char *js = fiq_report_caps_json(); printf("%s\n", js ? js : "nothing"); cJSON_free(js); return 0; }
    if (argc != 2 || strcmp(argv[1], "register")) { printf("usage: nuvoxel report|register\n"); return 1; }
    fiq_report_register_again();
    printf("registering again\n");
    return 0;
}

static int cmd_usb(int argc, char **argv)
{
    char m[120];
    if (argc == 2 && !strcmp(argv[1], "test")) { usb_printer_test(m, sizeof(m)); printf("%s\n", m); return 0; }
    if (argc == 3 && !strcmp(argv[1], "width")) { usb_printer_width(atoi(argv[2])); return 0; }
    if (argc == 3 && !strcmp(argv[1], "code")) { usb_scanner_code(argv[2]); return 0; }
    if (argc != 1) { printf("usage: usb | usb test | usb width <dots> | usb code <barcode>\n"); return 1; }
    usb_info_t u[USB_DEVS];
    int n = usb_port_list(u);
    if (!n) printf("nothing is plugged in\n");
    for (int i = 0; i < n; i++) printf("%04X:%04X %s \"%s\" \"%s\" serial \"%s\": %s%s%s\n", u[i].vid, u[i].pid, usb_kind_key(u[i].kind),
                                       u[i].maker, u[i].name, u[i].serial, u[i].working ? "working" : "not in use", u[i].note[0] ? ", " : "", u[i].note);
    return 0;
}

static int cmd_pair(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "accept")) printf(panel_id_accept() ? "paired with the attached machine\n" : "no identified machine attached\n");
    else if (argc == 2 && !strcmp(argv[1], "forget")) { panel_id_forget(); printf("pairing forgotten\n"); }
    else if (argc == 3 && !strcmp(argv[1], "name")) panel_id_set_manual(argv[2], NULL);
    else if (argc == 3 && !strcmp(argv[1], "wifi-ip")) panel_id_set_manual(NULL, argv[2]);
    else if (argc != 1) { printf("usage: pair [accept|forget|name <name>|wifi-ip <ip>]\n"); return 1; }
    panel_model_t m;
    panel_model_snapshot(&m);
    static const char *const st[] = {"none", "ok", "new", "MISMATCH"};
    printf("machine %s (%s, fw %s, serial \"%s\", USB serial \"%s\", Wi-Fi %s); paired with %s; pairing %s; hostname %s\n",
           m.machine_name, m.mach_model, m.firmware, m.mach_sn, m.mach_serial, m.mach_wifi_ip[0] ? m.mach_wifi_ip : "unknown",
           m.paired_name[0] ? m.paired_name : "(none)", st[m.pair], m.hostname);
    return 0;
}

static int cmd_reboot(int argc, char **argv)
{
    bool force = argc == 2 && !strcmp(argv[1], "force");
    ota_err_t err = {0};
    if (!ota_restart("Restarting (serial console)", !force, &err)) {
        printf("refused (%s): %s. \"reboot force\" restarts anyway (the machine is not affected).\n", err.code, err.msg);
        return 1;
    }
    printf("restarting\n");
    return 0;
}

static int cmd_update(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "check")) { update_check_now(); printf("checking; run \"update\" in a few seconds\n"); return 0; }
    if (argc >= 2 && !strcmp(argv[1], "install")) {
        bool any = argc == 3 && !strcmp(argv[2], "unofficial");
        ota_err_t err = {0};
        if (!update_install(any, &err)) { printf("refused (%s): %s\n", err.code, err.msg); return 1; }
        printf("installing; the panel restarts into it once the machine is idle\n");
        return 0;
    }
    if (argc != 1) { printf("usage: update | update check | update install [unofficial]\n"); return 1; }
    update_info_t u;
    update_info(&u);
    printf("running %s (%s, %s), image %s\n", nv_update_running_version(), ota_running_partition(), ota_image_state(),
           CONFIG_FILLA_PANEL_IMAGE_ID);
    if (!u.checked) printf("not checked yet\n");
    else if (u.ok) printf("latest %s (%s)%s, checked %llds ago\n", u.rel.version, u.rel.label,
                          u.rel.newer ? ": update available" : ": up to date", (long long)u.age_s);
    if (u.error[0]) printf("last error (%s): %s\n", u.error_code, u.error);
    return 0;
}

static int cmd_crash(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "clear")) { bool ok = crash_clear(); printf("%s\n", ok ? "cleared" : "no coredump partition"); return ok ? 0 : 1; }
    if (argc != 1) { printf("usage: crash | crash clear\n"); return 1; }
    crash_info_t c;
    crash_info(&c);
    printf("last restart: %s\n", c.reset);
    if (!c.dump_supported) printf("no coredump partition (flash over USB once to add it)\n");
    else if (!c.have_dump) printf("no stored crash\n");
    else printf("stored crash: task \"%s\" pc 0x%08lx ra 0x%08lx mcause 0x%lx mtval 0x%lx, %s; app %s; %u bytes (GET /api/v1/crash)\n",
                c.task, (unsigned long)c.pc, (unsigned long)c.ra, (unsigned long)c.mcause, (unsigned long)c.mtval,
                c.reason[0] ? c.reason : "no reason", c.elf_sha, (unsigned)c.dump_size);
    return 0;
}

static int cmd_gamepad(int argc, char **argv)
{
    char msg[200];
    if (argc == 2 && !strcmp(argv[1], "pair")) { bool ok = gamepad_pair(msg, sizeof(msg)); printf("%s\n", msg); return ok ? 0 : 1; }
    if (argc == 2 && !strcmp(argv[1], "forget")) { bool ok = gamepad_forget(msg, sizeof(msg)); printf("%s\n", msg); return ok ? 0 : 1; }
    gamepad_info_t g;
    gamepad_info(&g);
    printf("bluetooth %s (%s)\n", g.supported ? "available" : "unavailable", g.detail);
    if (g.pairing) printf("pairing, %d s left\n", g.pairing_left_s);
    if (g.paired) printf("pad \"%s\" %s: %s, battery %d, rssi %d\n", g.name, g.address,
                         g.connected ? "connected" : "away", g.battery, g.connected ? g.rssi : 0);
    else printf("no pad paired\n");
    if (g.target) printf("spinnvill %s:%d %s%s\n", g.host, g.port, g.linked ? "linked" : "not linked", g.armed ? ", armed" : "");
    else printf("no spinnvill target\n");
    return 0;
}

void console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t rc = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    rc.prompt = "panel>";
    rc.max_cmdline_length = 160;
    esp_console_dev_uart_config_t uc = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    if (esp_console_new_repl_uart(&uc, &rc, &repl) != ESP_OK) { ESP_LOGW("console", "console unavailable"); return; }
    const esp_console_cmd_t cmds[] = {
        { .command = "info",     .help = "panel, machine, network and update state (JSON)", .func = cmd_info },
        { .command = "wifi",     .help = "wifi | wifi set <ssid> [password] | wifi clear  (the PANEL's Wi-Fi)", .func = cmd_wifi },
        { .command = "token",    .help = "token set <token> | token clear  (HTTP API admin token)", .func = cmd_token },
        { .command = "hostname", .help = "hostname <name> | hostname auto", .func = cmd_hostname },
        { .command = "nuvoxel",  .help = "nuvoxel report|register  (what nuvoxel.com is told; register again, for a new token)", .func = cmd_nuvoxel },
        { .command = "usb",      .help = "usb | usb test | usb width <dots> | usb code <barcode>  (what is plugged in; a test label; as if scanned)", .func = cmd_usb },
        { .command = "pair",     .help = "pair [accept|forget|name <name>|wifi-ip <ip>]", .func = cmd_pair },
        { .command = "gamepad",  .help = "gamepad | gamepad pair | gamepad forget  (the Bluetooth pad)", .func = cmd_gamepad },
        { .command = "update",   .help = "update | update check | update install [unofficial]  (releases on GitHub)", .func = cmd_update },
        { .command = "crash",    .help = "crash | crash clear  (why the panel last restarted, stored crash)", .func = cmd_crash },
        { .command = "perf",     .help = "perf  (how fast the screen draws, and what takes the processor)", .func = perf_cmd },
        { .command = "reboot",   .help = "reboot [force]  (restart the panel; never touches the machine)", .func = cmd_reboot },
    };
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) esp_console_cmd_register(&cmds[i]);
    esp_console_register_help_command();
    esp_console_start_repl(repl);
}

#else
static int cmd_gamepad(int argc, char **argv)
{
    char msg[200];
    if (argc == 2 && !strcmp(argv[1], "pair")) { bool ok = gamepad_pair(msg, sizeof(msg)); printf("%s\n", msg); return ok ? 0 : 1; }
    if (argc == 2 && !strcmp(argv[1], "forget")) { bool ok = gamepad_forget(msg, sizeof(msg)); printf("%s\n", msg); return ok ? 0 : 1; }
    gamepad_info_t g;
    gamepad_info(&g);
    printf("bluetooth %s (%s)\n", g.supported ? "available" : "unavailable", g.detail);
    if (g.pairing) printf("pairing, %d s left\n", g.pairing_left_s);
    if (g.paired) printf("pad \"%s\" %s: %s, battery %d, rssi %d\n", g.name, g.address,
                         g.connected ? "connected" : "away", g.battery, g.connected ? g.rssi : 0);
    else printf("no pad paired\n");
    if (g.target) printf("spinnvill %s:%d %s%s\n", g.host, g.port, g.linked ? "linked" : "not linked", g.armed ? ", armed" : "");
    else printf("no spinnvill target\n");
    return 0;
}

void console_start(void) {}
#endif
