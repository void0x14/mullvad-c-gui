/*
 * mullvad-c-gui - lightweight GTK3 frontend for the official Mullvad daemon.
 *
 * The VPN itself is the official mullvad-daemon. This program only runs the
 * official "mullvad" CLI through fork/exec (never a shell) and renders the
 * resulting state. It never runs as root and never touches the tunnel.
 */

#include <gtk/gtk.h>
#include <gio/gio.h>
#include <atk/atk.h>
#include <string.h>

#ifndef G_APPLICATION_DEFAULT_FLAGS
#define G_APPLICATION_DEFAULT_FLAGS ((GApplicationFlags)0)
#endif

#define MULLVAD_BIN "/usr/bin/mullvad"

#ifndef APP_VERSION
#define APP_VERSION "1.0.0"
#endif
#define POLL_INTERVAL_MS 2000
#define ACCOUNT_DIGITS 16

typedef struct {
    gchar *name;
    gchar *code;
} City;

typedef struct {
    gchar *name;
    gchar *code;
    GPtrArray *cities;
} Country;

typedef struct _App App;

typedef void (*CliDone)(App *app, gboolean ok, const gchar *out,
                        const gchar *err, gpointer data);

struct _App {
    GtkApplication *application;
    GtkWidget *window;

    GtkWidget *status_dot;
    GtkWidget *status_label;
    GtkWidget *detail_label;
    GtkWidget *connect_button;

    GtkWidget *country_combo;
    GtkWidget *city_combo;
    GtkWidget *apply_button;

    GtkWidget *account_label;
    GtkWidget *login_row;
    GtkWidget *account_entry;
    GtkWidget *login_button;
    GtkWidget *logout_button;

    GtkWidget *lockdown_switch;
    GtkWidget *lan_switch;
    GtkWidget *autoconnect_switch;

    GtkWidget *message_label;

    GPtrArray *countries;

    gchar *state;
    gboolean poll_inflight;
    gboolean updating_switches;
};

/* ------------------------------------------------------------------------- */
/* small helpers                                                             */
/* ------------------------------------------------------------------------- */

static void add_class(GtkWidget *widget, const gchar *klass)
{
    gtk_style_context_add_class(gtk_widget_get_style_context(widget), klass);
}

static gchar *clean_cli_error(const gchar *err)
{
    if (!err || !*err)
        return g_strdup("The command failed.");

    gchar *text = g_strdup(err);
    g_strstrip(text);

    if (g_str_has_prefix(text, "Error: ")) {
        gchar *stripped = g_strdup(text + strlen("Error: "));
        g_free(text);
        text = stripped;
        g_strstrip(text);
    }

    gchar *newline = strchr(text, '\n');
    if (newline)
        *newline = '\0';

    if (!*text) {
        g_free(text);
        return g_strdup("The command failed.");
    }
    return text;
}

static gchar *digits_only(const gchar *text)
{
    GString *out = g_string_new(NULL);
    if (text) {
        for (const gchar *p = text; *p; p++) {
            if (g_ascii_isdigit(*p))
                g_string_append_c(out, *p);
        }
    }
    return g_string_free(out, FALSE);
}

/* ------------------------------------------------------------------------- */
/* JSON helpers for "mullvad status -j"                                      */
/* ------------------------------------------------------------------------- */

static const gchar *json_find_value(const gchar *json, const gchar *key)
{
    if (!json || !key)
        return NULL;

    gchar *needle = g_strdup_printf("\"%s\":", key);
    gsize needle_len = strlen(needle);
    const gchar *found = strstr(json, needle);
    g_free(needle);
    if (!found)
        return NULL;

    found += needle_len;
    while (*found == ' ')
        found++;
    return found;
}

static gchar *json_string(const gchar *json, const gchar *key)
{
    const gchar *p = json_find_value(json, key);
    if (!p || *p != '"')
        return NULL;

    p++;
    GString *out = g_string_new(NULL);
    while (*p) {
        if (*p == '"')
            break;
        if (*p == '\\') {
            p++;
            switch (*p) {
            case '"':  g_string_append_c(out, '"');  break;
            case '\\': g_string_append_c(out, '\\'); break;
            case '/':  g_string_append_c(out, '/');  break;
            case 'b':  g_string_append_c(out, '\b'); break;
            case 'f':  g_string_append_c(out, '\f'); break;
            case 'n':  g_string_append_c(out, '\n'); break;
            case 'r':  g_string_append_c(out, '\r'); break;
            case 't':  g_string_append_c(out, '\t'); break;
            case 'u': {
                guint code = 0;
                for (gint i = 0; i < 4; i++) {
                    if (!g_ascii_isxdigit(p[1]))
                        break;
                    p++;
                    code = (code << 4) | (guint)g_ascii_xdigit_value(*p);
                }
                gchar buf[8] = {0};
                gint len = g_unichar_to_utf8((gunichar)code, buf);
                g_string_append_len(out, buf, len);
                break;
            }
            default:
                break;
            }
            if (*p)
                p++;
        } else {
            g_string_append_c(out, *p++);
        }
    }
    return g_string_free(out, FALSE);
}

static gboolean json_bool(const gchar *json, const gchar *key, gboolean fallback)
{
    const gchar *p = json_find_value(json, key);
    if (!p)
        return fallback;
    if (g_str_has_prefix(p, "true"))
        return TRUE;
    if (g_str_has_prefix(p, "false"))
        return FALSE;
    return fallback;
}

/* ------------------------------------------------------------------------- */
/* asynchronous CLI runner (GSubprocess, argv only, no shell)                */
/* ------------------------------------------------------------------------- */

typedef struct {
    App *app;
    CliDone done;
    gpointer data;
    GDestroyNotify data_destroy;
} CliCall;

static void cli_call_free(CliCall *call)
{
    if (!call)
        return;
    if (call->data_destroy)
        call->data_destroy(call->data);
    g_free(call);
}

static void cli_communicate_done(GObject *source, GAsyncResult *result,
                                 gpointer user_data)
{
    CliCall *call = user_data;
    GSubprocess *process = G_SUBPROCESS(source);
    GError *error = NULL;
    gchar *out = NULL;
    gchar *err = NULL;

    gboolean communicated = g_subprocess_communicate_utf8_finish(
        process, result, &out, &err, &error);
    gboolean ok = communicated && g_subprocess_get_successful(process);

    if (!communicated) {
        g_free(err);
        err = g_strdup((error && error->message) ? error->message
                                                 : "command failed");
        g_clear_error(&error);
    }

    if (call->done)
        call->done(call->app, ok, out, err, call->data);

    g_free(out);
    g_free(err);
    g_object_unref(process);
    cli_call_free(call);
}

static void run_cli(App *app, const gchar *const *argv, CliDone done,
                    gpointer data, GDestroyNotify data_destroy)
{
    GError *error = NULL;
    GSubprocess *process = g_subprocess_newv(
        argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
        &error);

    if (!process) {
        if (done)
            done(app, FALSE, NULL,
                 (error && error->message) ? error->message
                                           : "could not start mullvad",
                 data);
        g_clear_error(&error);
        if (data_destroy)
            data_destroy(data);
        return;
    }

    CliCall *call = g_new0(CliCall, 1);
    call->app = app;
    call->done = done;
    call->data = data;
    call->data_destroy = data_destroy;

    g_subprocess_communicate_utf8_async(process, NULL, NULL,
                                        cli_communicate_done, call);
}

/* ------------------------------------------------------------------------- */
/* UI state                                                                  */
/* ------------------------------------------------------------------------- */

static void show_message(App *app, gboolean is_error, const gchar *format, ...)
{
    if (!app->window || !app->message_label)
        return;

    va_list args;
    va_start(args, format);
    gchar *text = g_strdup_vprintf(format, args);
    va_end(args);

    GtkStyleContext *ctx = gtk_widget_get_style_context(app->message_label);
    gtk_style_context_remove_class(ctx, "message-error");
    gtk_style_context_remove_class(ctx, "message-ok");
    gtk_style_context_add_class(ctx, is_error ? "message-error" : "message-ok");

    gtk_label_set_text(GTK_LABEL(app->message_label), text);
    gtk_widget_set_visible(app->message_label, TRUE);
    g_free(text);
}

static void set_status(App *app, const gchar *text, const gchar *detail,
                       const gchar *dot_class)
{
    gtk_label_set_text(GTK_LABEL(app->status_label), text);
    gtk_label_set_text(GTK_LABEL(app->detail_label), detail ? detail : "");

    GtkStyleContext *ctx = gtk_widget_get_style_context(app->status_dot);
    gtk_style_context_remove_class(ctx, "status-connected");
    gtk_style_context_remove_class(ctx, "status-disconnected");
    gtk_style_context_remove_class(ctx, "status-connecting");
    gtk_style_context_remove_class(ctx, "status-error");
    gtk_style_context_add_class(ctx, dot_class);
}

static void update_connect_button(App *app)
{
    const gchar *state = app->state ? app->state : "disconnected";
    GtkStyleContext *ctx =
        gtk_widget_get_style_context(app->connect_button);
    gboolean suggested = FALSE;

    if (g_strcmp0(state, "connected") == 0) {
        gtk_button_set_label(GTK_BUTTON(app->connect_button), "Disconnect");
        gtk_widget_set_sensitive(app->connect_button, TRUE);
    } else if (g_strcmp0(state, "connecting") == 0) {
        gtk_button_set_label(GTK_BUTTON(app->connect_button), "Cancel");
        gtk_widget_set_sensitive(app->connect_button, TRUE);
    } else if (g_strcmp0(state, "disconnecting") == 0) {
        gtk_button_set_label(GTK_BUTTON(app->connect_button),
                             "Disconnecting...");
        gtk_widget_set_sensitive(app->connect_button, FALSE);
    } else {
        gtk_button_set_label(GTK_BUTTON(app->connect_button), "Connect");
        gtk_widget_set_sensitive(app->connect_button, TRUE);
        suggested = TRUE;
    }

    if (suggested)
        gtk_style_context_add_class(ctx, "suggested-action");
    else
        gtk_style_context_remove_class(ctx, "suggested-action");
}

static void request_status(App *app);

static void on_status(App *app, gboolean ok, const gchar *out,
                      const gchar *err, gpointer data)
{
    (void)data;
    app->poll_inflight = FALSE;
    if (!app->window)
        return;

    if (!ok) {
        gchar *message = clean_cli_error(err);
        set_status(app, "Daemon unreachable",
                   "Start it with: systemctl start mullvad-daemon",
                   "status-error");
        show_message(app, TRUE, "%s", message);
        g_free(message);
        gtk_widget_set_sensitive(app->connect_button, FALSE);
        return;
    }

    gchar *state = json_string(out, "state");
    if (!state) {
        set_status(app, "Unknown state", "The daemon returned no state.",
                   "status-error");
        return;
    }

    gchar *city = json_string(out, "city");
    gchar *country = json_string(out, "country");
    gchar *ipv4 = json_string(out, "ipv4");
    gboolean exit_ip = json_bool(out, "mullvad_exit_ip", FALSE);
    gboolean locked_down = json_bool(out, "locked_down", FALSE);

    GString *detail = g_string_new(NULL);
    if (city && country)
        g_string_append_printf(detail, "%s, %s", city, country);
    else if (country)
        g_string_append(detail, country);

    if (ipv4 && *ipv4) {
        if (detail->len)
            g_string_append(detail, " - ");
        g_string_append_printf(detail, "%s %s",
                               exit_ip ? "Exit IP" : "IP", ipv4);
    }

    if (g_strcmp0(state, "connected") == 0) {
        set_status(app, "Connected",
                   detail->len ? detail->str : "Tunnel is up.",
                   "status-connected");
    } else if (g_strcmp0(state, "connecting") == 0) {
        set_status(app, "Connecting...", "Establishing the tunnel.",
                   "status-connecting");
    } else if (g_strcmp0(state, "disconnecting") == 0) {
        set_status(app, "Disconnecting...", "Closing the tunnel.",
                   "status-connecting");
    } else if (g_strcmp0(state, "error") == 0) {
        gchar *reason = json_string(out, "reason");
        gchar *reason_text = NULL;
        if (reason && *reason) {
            reason_text = g_strdup(reason);
            for (gchar *p = reason_text; *p; p++) {
                if (*p == '_')
                    *p = ' ';
            }
        }
        set_status(app, "Connection error",
                   reason_text ? reason_text
                               : "Try again or choose another location.",
                   "status-error");
        g_free(reason_text);
        g_free(reason);
    } else {
        if (locked_down) {
            if (detail->len)
                g_string_append(detail, " - ");
            g_string_append(detail, "Internet blocked by kill switch");
        }
        set_status(app, "Disconnected",
                   detail->len ? detail->str : "Not connected.",
                   "status-disconnected");
    }

    g_free(app->state);
    app->state = state;

    g_free(city);
    g_free(country);
    g_free(ipv4);
    g_string_free(detail, TRUE);

    update_connect_button(app);
}

static void request_status(App *app)
{
    if (!app->window || app->poll_inflight)
        return;

    app->poll_inflight = TRUE;
    const gchar *argv[] = { MULLVAD_BIN, "status", "-j", NULL };
    run_cli(app, argv, on_status, NULL, NULL);
}

static gboolean poll_status_cb(gpointer user_data)
{
    request_status((App *)user_data);
    return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------------------- */
/* actions                                                                   */
/* ------------------------------------------------------------------------- */

static void on_simple_action(App *app, gboolean ok, const gchar *out,
                             const gchar *err, gpointer data)
{
    (void)out;
    (void)data;
    if (!app->window)
        return;

    if (!ok) {
        gchar *message = clean_cli_error(err);
        show_message(app, TRUE, "%s", message);
        g_free(message);
    }
    request_status(app);
}

static void on_connect_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    if (!app->window)
        return;

    const gchar *state = app->state ? app->state : "";
    gboolean cancel = g_strcmp0(state, "connected") == 0 ||
                      g_strcmp0(state, "connecting") == 0;
    const gchar *argv[] = { MULLVAD_BIN,
                            cancel ? "disconnect" : "connect", NULL };
    run_cli(app, argv, on_simple_action, NULL, NULL);
}

/* ------------------------------------------------------------------------- */
/* account                                                                   */
/* ------------------------------------------------------------------------- */

static void refresh_account(App *app);

static void on_account(App *app, gboolean ok, const gchar *out,
                       const gchar *err, gpointer data)
{
    (void)err;
    (void)data;
    if (!app->window)
        return;

    if (!ok) {
        gtk_label_set_text(GTK_LABEL(app->account_label),
                           "Account status unavailable");
        return;
    }

    gchar *text = g_strdup(out ? out : "");
    g_strstrip(text);
    gboolean logged_in = *text && !g_str_has_prefix(text, "Not logged in");

    if (logged_in) {
        gtk_label_set_text(GTK_LABEL(app->account_label), text);
        gtk_widget_set_visible(app->login_row, FALSE);
        gtk_widget_set_visible(app->logout_button, TRUE);
    } else {
        gtk_label_set_text(GTK_LABEL(app->account_label), "Not logged in");
        gtk_widget_set_visible(app->login_row, TRUE);
        gtk_widget_set_visible(app->logout_button, FALSE);
    }
    g_free(text);
}

static void refresh_account(App *app)
{
    if (!app->window)
        return;
    const gchar *argv[] = { MULLVAD_BIN, "account", "get", NULL };
    run_cli(app, argv, on_account, NULL, NULL);
}

static void on_login_done(App *app, gboolean ok, const gchar *out,
                          const gchar *err, gpointer data)
{
    (void)out;
    (void)data;
    if (!app->window)
        return;

    gtk_widget_set_sensitive(app->account_entry, TRUE);
    gtk_widget_set_sensitive(app->login_button, TRUE);
    gtk_button_set_label(GTK_BUTTON(app->login_button), "Log in");

    if (!ok) {
        gchar *message = clean_cli_error(err);
        show_message(app, TRUE, "%s", message);
        g_free(message);
        return;
    }

    gtk_entry_set_text(GTK_ENTRY(app->account_entry), "");
    show_message(app, FALSE, "Logged in.");
    refresh_account(app);
    request_status(app);
}

static void on_login_clicked(GtkWidget *widget, gpointer user_data)
{
    (void)widget;
    App *app = user_data;
    if (!app->window)
        return;

    const gchar *raw =
        gtk_entry_get_text(GTK_ENTRY(app->account_entry));
    gchar *number = digits_only(raw);

    if (strlen(number) != ACCOUNT_DIGITS) {
        show_message(app, TRUE, "Account number must be %d digits.",
                     ACCOUNT_DIGITS);
        g_free(number);
        return;
    }

    gtk_widget_set_sensitive(app->account_entry, FALSE);
    gtk_widget_set_sensitive(app->login_button, FALSE);
    gtk_button_set_label(GTK_BUTTON(app->login_button), "Logging in...");

    const gchar *argv[] = { MULLVAD_BIN, "account", "login", number, NULL };
    run_cli(app, argv, on_login_done, number, g_free);
}

static void on_logout_done(App *app, gboolean ok, const gchar *out,
                           const gchar *err, gpointer data)
{
    (void)out;
    (void)data;
    if (!app->window)
        return;

    gtk_widget_set_sensitive(app->logout_button, TRUE);

    if (!ok) {
        gchar *message = clean_cli_error(err);
        show_message(app, TRUE, "%s", message);
        g_free(message);
        return;
    }

    show_message(app, FALSE, "Logged out.");
    refresh_account(app);
    request_status(app);
}

static void on_logout_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    if (!app->window)
        return;

    gtk_widget_set_sensitive(app->logout_button, FALSE);
    const gchar *argv[] = { MULLVAD_BIN, "account", "logout", NULL };
    run_cli(app, argv, on_logout_done, NULL, NULL);
}

/* ------------------------------------------------------------------------- */
/* settings                                                                  */
/* ------------------------------------------------------------------------- */

typedef struct {
    GtkWidget *widget;
    gboolean value;
} SettingChange;

static void set_switch_value(App *app, GtkWidget *widget, gboolean value)
{
    app->updating_switches = TRUE;
    gtk_switch_set_active(GTK_SWITCH(widget), value);
    app->updating_switches = FALSE;
    gtk_widget_set_sensitive(widget, TRUE);
}

static void on_setting_done(App *app, gboolean ok, const gchar *out,
                            const gchar *err, gpointer data)
{
    (void)out;
    SettingChange *change = data;
    if (!app->window)
        return;

    if (!ok) {
        app->updating_switches = TRUE;
        gtk_switch_set_active(GTK_SWITCH(change->widget), !change->value);
        app->updating_switches = FALSE;

        gchar *message = clean_cli_error(err);
        show_message(app, TRUE, "%s", message);
        g_free(message);
    }
}

static void on_lockdown_toggled(GtkSwitch *widget, GParamSpec *pspec,
                                gpointer user_data)
{
    (void)pspec;
    App *app = user_data;
    if (app->updating_switches || !app->window)
        return;

    gboolean value = gtk_switch_get_active(widget);
    SettingChange *change = g_new0(SettingChange, 1);
    change->widget = GTK_WIDGET(widget);
    change->value = value;

    const gchar *argv[] = { MULLVAD_BIN, "lockdown-mode", "set",
                            value ? "on" : "off", NULL };
    run_cli(app, argv, on_setting_done, change, g_free);
}

static void on_lan_toggled(GtkSwitch *widget, GParamSpec *pspec,
                           gpointer user_data)
{
    (void)pspec;
    App *app = user_data;
    if (app->updating_switches || !app->window)
        return;

    gboolean value = gtk_switch_get_active(widget);
    SettingChange *change = g_new0(SettingChange, 1);
    change->widget = GTK_WIDGET(widget);
    change->value = value;

    const gchar *argv[] = { MULLVAD_BIN, "lan", "set",
                            value ? "allow" : "block", NULL };
    run_cli(app, argv, on_setting_done, change, g_free);
}

static void on_autoconnect_toggled(GtkSwitch *widget, GParamSpec *pspec,
                                   gpointer user_data)
{
    (void)pspec;
    App *app = user_data;
    if (app->updating_switches || !app->window)
        return;

    gboolean value = gtk_switch_get_active(widget);
    SettingChange *change = g_new0(SettingChange, 1);
    change->widget = GTK_WIDGET(widget);
    change->value = value;

    const gchar *argv[] = { MULLVAD_BIN, "auto-connect", "set",
                            value ? "on" : "off", NULL };
    run_cli(app, argv, on_setting_done, change, g_free);
}

static gboolean output_ends_with(const gchar *out, const gchar *suffix)
{
    if (!out)
        return FALSE;
    gchar *text = g_strdup(out);
    g_strstrip(text);
    gboolean match = g_str_has_suffix(text, suffix);
    g_free(text);
    return match;
}

static void on_lockdown_get(App *app, gboolean ok, const gchar *out,
                            const gchar *err, gpointer data)
{
    (void)err;
    (void)data;
    if (!app->window)
        return;
    if (!ok) {
        gtk_widget_set_sensitive(app->lockdown_switch, FALSE);
        return;
    }
    set_switch_value(app, app->lockdown_switch,
                     output_ends_with(out, ": on"));
}

static void on_lan_get(App *app, gboolean ok, const gchar *out,
                       const gchar *err, gpointer data)
{
    (void)err;
    (void)data;
    if (!app->window)
        return;
    if (!ok) {
        gtk_widget_set_sensitive(app->lan_switch, FALSE);
        return;
    }
    set_switch_value(app, app->lan_switch,
                     output_ends_with(out, ": allow"));
}

static void on_autoconnect_get(App *app, gboolean ok, const gchar *out,
                               const gchar *err, gpointer data)
{
    (void)err;
    (void)data;
    if (!app->window)
        return;
    if (!ok) {
        gtk_widget_set_sensitive(app->autoconnect_switch, FALSE);
        return;
    }
    set_switch_value(app, app->autoconnect_switch,
                     output_ends_with(out, ": on"));
}

static void load_settings(App *app)
{
    const gchar *lockdown[] = { MULLVAD_BIN, "lockdown-mode", "get", NULL };
    const gchar *lan[] = { MULLVAD_BIN, "lan", "get", NULL };
    const gchar *auto_connect[] = { MULLVAD_BIN, "auto-connect", "get", NULL };

    run_cli(app, lockdown, on_lockdown_get, NULL, NULL);
    run_cli(app, lan, on_lan_get, NULL, NULL);
    run_cli(app, auto_connect, on_autoconnect_get, NULL, NULL);
}

/* ------------------------------------------------------------------------- */
/* relays                                                                    */
/* ------------------------------------------------------------------------- */

static void city_free(gpointer data)
{
    City *city = data;
    g_free(city->name);
    g_free(city->code);
    g_free(city);
}

static void country_free(gpointer data)
{
    Country *country = data;
    g_free(country->name);
    g_free(country->code);
    g_ptr_array_free(country->cities, TRUE);
    g_free(country);
}

static Country *find_country(App *app, const gchar *code)
{
    if (!code)
        return NULL;
    for (guint i = 0; i < app->countries->len; i++) {
        Country *country = g_ptr_array_index(app->countries, i);
        if (g_strcmp0(country->code, code) == 0)
            return country;
    }
    return NULL;
}

static gboolean parse_name_code(const gchar *line, gchar **name,
                                gchar **code)
{
    const gchar *open = strrchr(line, '(');
    if (!open)
        return FALSE;

    const gchar *close = strchr(open, ')');
    if (!close)
        return FALSE;

    gsize code_len = (gsize)(close - open - 1);
    if (code_len < 2 || code_len > 3)
        return FALSE;

    for (gsize i = 1; i <= code_len; i++) {
        if (!g_ascii_islower(open[i]))
            return FALSE;
    }

    gchar *parsed_name = g_strndup(line, (gsize)(open - line));
    g_strstrip(parsed_name);
    if (!*parsed_name) {
        g_free(parsed_name);
        return FALSE;
    }

    *name = parsed_name;
    *code = g_strndup(open + 1, code_len);
    return TRUE;
}

static void parse_relays(App *app, const gchar *text)
{
    g_ptr_array_set_size(app->countries, 0);
    if (!text)
        return;

    gchar **lines = g_strsplit(text, "\n", -1);
    Country *current = NULL;

    for (gchar **line_ptr = lines; *line_ptr; line_ptr++) {
        const gchar *line = *line_ptr;
        if (!*line)
            continue;

        if (line[0] == '\t') {
            if (line[1] == '\t' || !current)
                continue;

            gchar *trimmed = g_strdup(line + 1);
            gchar *name = NULL;
            gchar *code = NULL;
            if (parse_name_code(trimmed, &name, &code) &&
                strlen(code) == 3) {
                City *city = g_new0(City, 1);
                city->name = name;
                city->code = code;
                g_ptr_array_add(current->cities, city);
            } else {
                g_free(name);
                g_free(code);
            }
            g_free(trimmed);
        } else {
            gchar *name = NULL;
            gchar *code = NULL;
            if (parse_name_code(line, &name, &code) &&
                strlen(code) == 2) {
                Country *country = g_new0(Country, 1);
                country->name = name;
                country->code = code;
                country->cities = g_ptr_array_new_with_free_func(city_free);
                g_ptr_array_add(app->countries, country);
                current = country;
            } else {
                g_free(name);
                g_free(code);
                current = NULL;
            }
        }
    }
    g_strfreev(lines);
}

static void populate_cities(App *app, const gchar *selected_city)
{
    const gchar *country_code =
        gtk_combo_box_get_active_id(GTK_COMBO_BOX(app->country_combo));
    GtkComboBoxText *combo = GTK_COMBO_BOX_TEXT(app->city_combo);

    gtk_combo_box_text_remove_all(combo);
    gtk_combo_box_text_append(combo, "", "Any city");

    Country *country = find_country(app, country_code);
    if (country) {
        for (guint i = 0; i < country->cities->len; i++) {
            City *city = g_ptr_array_index(country->cities, i);
            gtk_combo_box_text_append(combo, city->code, city->name);
        }
    }

    gtk_widget_set_sensitive(app->city_combo, country != NULL);

    if (selected_city && *selected_city) {
        if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo),
                                         selected_city))
            gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
    } else {
        gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
    }
}

static void populate_countries(App *app, const gchar *selected_code,
                               const gchar *selected_city)
{
    GtkComboBoxText *combo = GTK_COMBO_BOX_TEXT(app->country_combo);
    gtk_combo_box_text_remove_all(combo);
    gtk_combo_box_text_append(combo, "any", "Any location");

    for (guint i = 0; i < app->countries->len; i++) {
        Country *country = g_ptr_array_index(app->countries, i);
        gtk_combo_box_text_append(combo, country->code, country->name);
    }

    gtk_widget_set_sensitive(app->country_combo, TRUE);
    gtk_widget_set_sensitive(app->apply_button, TRUE);

    if (!selected_code ||
        !gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), selected_code))
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), "any");

    populate_cities(app, selected_city);
}

static void on_country_changed(GtkComboBox *combo, gpointer user_data)
{
    (void)combo;
    populate_cities((App *)user_data, NULL);
}

static void on_relay_constraints(App *app, gboolean ok, const gchar *out,
                                 const gchar *err, gpointer data)
{
    (void)err;
    (void)data;
    if (!app->window)
        return;

    gchar *country_code = NULL;
    gchar *city_code = NULL;

    if (ok && out) {
        const gchar *location = strstr(out, "Location:");
        if (location) {
            location += strlen("Location:");
            gchar *line = g_strdup(location);
            gchar *newline = strchr(line, '\n');
            if (newline)
                *newline = '\0';
            g_strstrip(line);

            const gchar *country_kw = strstr(line, "country ");
            const gchar *city_kw = strstr(line, "city ");

            if (country_kw) {
                country_code = g_strndup(country_kw + strlen("country "), 2);
            } else if (city_kw) {
                city_code = g_strndup(city_kw + strlen("city "), 3);
                const gchar *comma = strstr(city_kw, ", ");
                if (comma)
                    country_code = g_strndup(comma + 2, 2);
            }
            g_free(line);
        }
    }

    populate_countries(app, country_code, city_code);
    g_free(country_code);
    g_free(city_code);
}

static void on_relay_list(App *app, gboolean ok, const gchar *out,
                          const gchar *err, gpointer data)
{
    (void)data;
    if (!app->window)
        return;

    if (!ok) {
        gchar *message = clean_cli_error(err);
        show_message(app, TRUE, "Relay list failed: %s", message);
        g_free(message);

        gtk_combo_box_text_remove_all(
            GTK_COMBO_BOX_TEXT(app->country_combo));
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->country_combo),
                                  "unavailable", "Locations unavailable");
        gtk_widget_set_sensitive(app->country_combo, FALSE);
        gtk_widget_set_sensitive(app->city_combo, FALSE);
        gtk_widget_set_sensitive(app->apply_button, FALSE);
        return;
    }

    parse_relays(app, out);
    if (app->countries->len == 0) {
        show_message(app, TRUE, "No relays returned by the daemon.");
        return;
    }

    const gchar *argv[] = { MULLVAD_BIN, "relay", "get", NULL };
    run_cli(app, argv, on_relay_constraints, NULL, NULL);
}

static void load_relays(App *app)
{
    const gchar *argv[] = { MULLVAD_BIN, "relay", "list", NULL };
    run_cli(app, argv, on_relay_list, NULL, NULL);
}

static void on_apply_done(App *app, gboolean ok, const gchar *out,
                          const gchar *err, gpointer data)
{
    (void)out;
    (void)data;
    if (!app->window)
        return;

    gtk_widget_set_sensitive(app->apply_button, TRUE);

    if (!ok) {
        gchar *message = clean_cli_error(err);
        show_message(app, TRUE, "%s", message);
        g_free(message);
        return;
    }

    show_message(app, FALSE, "Location updated.");
    request_status(app);
}

static void on_apply_location(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    if (!app->window)
        return;

    const gchar *country_code =
        gtk_combo_box_get_active_id(GTK_COMBO_BOX(app->country_combo));
    const gchar *city_code =
        gtk_combo_box_get_active_id(GTK_COMBO_BOX(app->city_combo));

    if (!country_code || !*country_code ||
        g_strcmp0(country_code, "loading") == 0 ||
        g_strcmp0(country_code, "unavailable") == 0)
        return;

    const gchar *argv[8];
    guint n = 0;
    argv[n++] = MULLVAD_BIN;
    argv[n++] = "relay";
    argv[n++] = "set";
    argv[n++] = "location";

    if (g_strcmp0(country_code, "any") == 0) {
        argv[n++] = "any";
    } else {
        argv[n++] = country_code;
        if (city_code && *city_code)
            argv[n++] = city_code;
    }
    argv[n] = NULL;

    gtk_widget_set_sensitive(app->apply_button, FALSE);
    run_cli(app, argv, on_apply_done, NULL, NULL);
}

/* ------------------------------------------------------------------------- */
/* window                                                                    */
/* ------------------------------------------------------------------------- */

static void on_window_destroy(GtkWidget *widget, gpointer user_data)
{
    (void)widget;
    App *app = user_data;
    app->window = NULL;
}

static GtkWidget *section_label(const gchar *text)
{
    GtkWidget *label = gtk_label_new(text);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    add_class(label, "section");
    return label;
}

static void add_switch_row(GtkGrid *grid, gint row, const gchar *title,
                           const gchar *description, GtkWidget **out_switch)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(box, TRUE);

    GtkWidget *title_label = gtk_label_new(title);
    gtk_widget_set_halign(title_label, GTK_ALIGN_START);
    add_class(title_label, "row-title");
    gtk_box_pack_start(GTK_BOX(box), title_label, FALSE, FALSE, 0);

    if (description) {
        GtkWidget *desc = gtk_label_new(description);
        gtk_label_set_line_wrap(GTK_LABEL(desc), TRUE);
        gtk_label_set_xalign(GTK_LABEL(desc), 0.0f);
        gtk_widget_set_halign(desc, GTK_ALIGN_START);
        gtk_widget_set_opacity(desc, 0.7);
        gtk_box_pack_start(GTK_BOX(box), desc, FALSE, FALSE, 0);
    }

    GtkWidget *toggle = gtk_switch_new();
    gtk_widget_set_valign(toggle, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(toggle, GTK_ALIGN_END);
    atk_object_set_name(gtk_widget_get_accessible(toggle), title);

    gtk_grid_attach(grid, box, 0, row, 1, 1);
    gtk_grid_attach(grid, toggle, 1, row, 1, 1);
    *out_switch = toggle;
}

static void build_window(App *app)
{
    GtkWidget *window = gtk_application_window_new(app->application);
    app->window = window;
    gtk_window_set_title(GTK_WINDOW(window), "Mullvad VPN");
    gtk_window_set_default_size(GTK_WINDOW(window), 440, 720);
    gtk_window_set_icon_name(GTK_WINDOW(window), "mullvad-c-gui");
    g_signal_connect(window, "destroy", G_CALLBACK(on_window_destroy), app);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_margin_start(root, 20);
    gtk_widget_set_margin_end(root, 20);
    gtk_widget_set_margin_top(root, 20);
    gtk_widget_set_margin_bottom(root, 20);
    gtk_container_add(GTK_CONTAINER(window), root);

    /* header ------------------------------------------------------------- */
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);

    GtkWidget *title = gtk_label_new("Mullvad VPN");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    add_class(title, "title");

    GtkWidget *status_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app->status_dot = gtk_label_new("\342\227\217");
    add_class(app->status_dot, "status-dot");
    add_class(app->status_dot, "status-disconnected");
    gtk_widget_set_valign(app->status_dot, GTK_ALIGN_CENTER);
    atk_object_set_name(gtk_widget_get_accessible(app->status_dot),
                        "Connection status");

    app->status_label = gtk_label_new("Checking...");
    add_class(app->status_label, "status-text");
    gtk_widget_set_halign(app->status_label, GTK_ALIGN_START);

    gtk_box_pack_start(GTK_BOX(status_row), app->status_dot, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status_row), app->status_label, FALSE, FALSE,
                       0);

    app->detail_label = gtk_label_new("");
    gtk_label_set_line_wrap(GTK_LABEL(app->detail_label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(app->detail_label), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(app->detail_label), TRUE);
    gtk_widget_set_opacity(app->detail_label, 0.7);

    gtk_box_pack_start(GTK_BOX(header), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(header), status_row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(header), app->detail_label, FALSE, FALSE, 0);

    /* primary action ----------------------------------------------------- */
    app->connect_button = gtk_button_new_with_label("Connect");
    gtk_widget_set_size_request(app->connect_button, -1, 46);
    add_class(app->connect_button, "suggested-action");
    gtk_widget_set_can_default(app->connect_button, TRUE);
    g_signal_connect(app->connect_button, "clicked",
                     G_CALLBACK(on_connect_clicked), app);

    /* location ----------------------------------------------------------- */
    GtkWidget *location_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(location_box), section_label("Location"),
                       FALSE, FALSE, 0);

    GtkWidget *location_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

    app->country_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->country_combo),
                              "loading", "Loading locations...");
    gtk_widget_set_sensitive(app->country_combo, FALSE);
    gtk_widget_set_hexpand(app->country_combo, TRUE);
    atk_object_set_name(gtk_widget_get_accessible(app->country_combo),
                        "Country");

    app->city_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->city_combo), "",
                              "Any city");
    gtk_widget_set_sensitive(app->city_combo, FALSE);
    gtk_widget_set_hexpand(app->city_combo, TRUE);
    atk_object_set_name(gtk_widget_get_accessible(app->city_combo), "City");

    app->apply_button = gtk_button_new_with_label("Apply");
    gtk_widget_set_sensitive(app->apply_button, FALSE);
    atk_object_set_name(gtk_widget_get_accessible(app->apply_button),
                        "Apply location");

    gtk_box_pack_start(GTK_BOX(location_row), app->country_combo, TRUE, TRUE,
                       0);
    gtk_box_pack_start(GTK_BOX(location_row), app->city_combo, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(location_row), app->apply_button, FALSE, FALSE,
                       0);
    gtk_box_pack_start(GTK_BOX(location_box), location_row, FALSE, FALSE, 0);

    g_signal_connect(app->country_combo, "changed",
                     G_CALLBACK(on_country_changed), app);
    g_signal_connect(app->apply_button, "clicked",
                     G_CALLBACK(on_apply_location), app);

    /* account ------------------------------------------------------------ */
    GtkWidget *account_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(account_box), section_label("Account"), FALSE,
                       FALSE, 0);

    app->account_label = gtk_label_new("Checking...");
    gtk_label_set_line_wrap(GTK_LABEL(app->account_label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(app->account_label), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(app->account_label), TRUE);
    gtk_box_pack_start(GTK_BOX(account_box), app->account_label, FALSE, FALSE,
                       0);

    app->login_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app->account_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->account_entry),
                                   "16-digit account number");
    gtk_entry_set_input_purpose(GTK_ENTRY(app->account_entry),
                                GTK_INPUT_PURPOSE_DIGITS);
    gtk_entry_set_max_length(GTK_ENTRY(app->account_entry), 32);
    gtk_widget_set_hexpand(app->account_entry, TRUE);
    atk_object_set_name(gtk_widget_get_accessible(app->account_entry),
                        "Account number");

    app->login_button = gtk_button_new_with_label("Log in");
    gtk_box_pack_start(GTK_BOX(app->login_row), app->account_entry, TRUE,
                       TRUE, 0);
    gtk_box_pack_start(GTK_BOX(app->login_row), app->login_button, FALSE,
                       FALSE, 0);
    gtk_box_pack_start(GTK_BOX(account_box), app->login_row, FALSE, FALSE, 0);

    app->logout_button = gtk_button_new_with_label("Log out");
    gtk_widget_set_halign(app->logout_button, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(account_box), app->logout_button, FALSE, FALSE,
                       0);

    g_signal_connect(app->login_button, "clicked",
                     G_CALLBACK(on_login_clicked), app);
    g_signal_connect(app->account_entry, "activate",
                     G_CALLBACK(on_login_clicked), app);
    g_signal_connect(app->logout_button, "clicked",
                     G_CALLBACK(on_logout_clicked), app);

    /* settings ----------------------------------------------------------- */
    GtkWidget *settings_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(settings_box), section_label("Settings"),
                       FALSE, FALSE, 0);

    GtkWidget *settings_grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(settings_grid), 12);
    gtk_grid_set_column_spacing(GTK_GRID(settings_grid), 16);

    add_switch_row(GTK_GRID(settings_grid), 0, "Kill switch",
                   "Block all traffic while the VPN is disconnected.",
                   &app->lockdown_switch);
    add_switch_row(GTK_GRID(settings_grid), 1, "Local network",
                   "Allow devices on your LAN to reach this computer.",
                   &app->lan_switch);
    add_switch_row(GTK_GRID(settings_grid), 2, "Connect at startup",
                   "Connect automatically when the VPN daemon starts.",
                   &app->autoconnect_switch);

    gtk_widget_set_sensitive(app->lockdown_switch, FALSE);
    gtk_widget_set_sensitive(app->lan_switch, FALSE);
    gtk_widget_set_sensitive(app->autoconnect_switch, FALSE);

    g_signal_connect(app->lockdown_switch, "notify::active",
                     G_CALLBACK(on_lockdown_toggled), app);
    g_signal_connect(app->lan_switch, "notify::active",
                     G_CALLBACK(on_lan_toggled), app);
    g_signal_connect(app->autoconnect_switch, "notify::active",
                     G_CALLBACK(on_autoconnect_toggled), app);

    gtk_box_pack_start(GTK_BOX(settings_box), settings_grid, FALSE, FALSE, 0);

    /* message ------------------------------------------------------------ */
    app->message_label = gtk_label_new(NULL);
    gtk_label_set_line_wrap(GTK_LABEL(app->message_label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(app->message_label), 0.0f);
    gtk_widget_set_visible(app->message_label, FALSE);

    /* assemble ----------------------------------------------------------- */
    gtk_box_pack_start(GTK_BOX(root), header, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), app->connect_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root),
                       gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE,
                       FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), location_box, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root),
                       gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE,
                       FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), account_box, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root),
                       gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE,
                       FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), settings_box, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), app->message_label, FALSE, FALSE, 0);

    gtk_widget_set_visible(app->logout_button, FALSE);
}

/* ------------------------------------------------------------------------- */
/* application                                                               */
/* ------------------------------------------------------------------------- */

static const gchar *APP_CSS =
    ".title { font-size: 20px; font-weight: 700; }"
    ".section { font-size: 12px; font-weight: 700; letter-spacing: 0.04em; }"
    ".row-title { font-weight: 600; }"
    ".status-text { font-size: 15px; font-weight: 600; }"
    ".status-dot { font-size: 16px; }"
    ".status-connected { color: #2ec27e; }"
    ".status-disconnected { color: #9a9996; }"
    ".status-connecting { color: #e5a50a; }"
    ".status-error { color: #e01b24; }"
    ".message-error { color: #e01b24; }"
    ".message-ok { color: #2ec27e; }";

static void load_css(void)
{
    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_data(provider, APP_CSS, -1, NULL);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
}

static void on_activate(GtkApplication *gtk_app, gpointer user_data)
{
    (void)gtk_app;
    App *app = user_data;

    if (app->window) {
        gtk_window_present(GTK_WINDOW(app->window));
        return;
    }

    load_css();
    build_window(app);
    gtk_widget_show_all(app->window);
    gtk_widget_set_visible(app->message_label, FALSE);
    gtk_widget_set_visible(app->logout_button, FALSE);
    gtk_window_set_default(GTK_WINDOW(app->window), app->connect_button);

    request_status(app);
    g_timeout_add(POLL_INTERVAL_MS, poll_status_cb, app);
    load_relays(app);
    load_settings(app);
    refresh_account(app);
}

static void on_quit(GSimpleAction *action, GVariant *parameter,
                    gpointer user_data)
{
    (void)action;
    (void)parameter;
    App *app = user_data;
    g_application_quit(G_APPLICATION(app->application));
}

static void app_free(App *app)
{
    g_ptr_array_free(app->countries, TRUE);
    g_free(app->state);
    g_free(app);
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (g_strcmp0(argv[i], "--version") == 0 ||
            g_strcmp0(argv[i], "-v") == 0) {
            g_print("mullvad-c-gui %s\n", APP_VERSION);
            return 0;
        }
        if (g_strcmp0(argv[i], "--help") == 0 ||
            g_strcmp0(argv[i], "-h") == 0) {
            g_print("mullvad-c-gui %s\n"
                    "GTK3 frontend for the official Mullvad daemon.\n\n"
                    "Usage: mullvad-c-gui [OPTION]\n\n"
                    "Options:\n"
                    "  -h, --help     show this help and exit\n"
                    "  -v, --version  show the version and exit\n\n"
                    "Without options the window opens and talks to mullvad-daemon\n"
                    "through /usr/bin/mullvad.\n",
                    APP_VERSION);
            return 0;
        }
    }

    g_set_application_name("Mullvad VPN");

    App *app = g_new0(App, 1);
    app->countries = g_ptr_array_new_with_free_func(country_free);

    GtkApplication *gtk_app = gtk_application_new(
        "io.github.void0x14.mullvadcgui", G_APPLICATION_DEFAULT_FLAGS);
    app->application = gtk_app;

    g_signal_connect(gtk_app, "activate", G_CALLBACK(on_activate), app);

    GSimpleAction *quit_action = g_simple_action_new("quit", NULL);
    g_signal_connect(quit_action, "activate", G_CALLBACK(on_quit), app);
    g_action_map_add_action(G_ACTION_MAP(gtk_app), G_ACTION(quit_action));
    g_object_unref(quit_action);
    gtk_application_set_accels_for_action(gtk_app, "app.quit",
                                          (const char *[]){ "<Primary>q", NULL });

    gint status = g_application_run(G_APPLICATION(gtk_app), argc, argv);

    g_object_unref(gtk_app);
    app_free(app);
    return status;
}
