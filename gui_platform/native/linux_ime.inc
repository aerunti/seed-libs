/* linux_ime.inc — native IBus input-method client for native/linux.c.
 *
 * Activated when SEED_IME=ibus. Connects to the user's IBus daemon, routes
 * key presses for editable widgets through the active engine, and queues
 * bounded pre-edit/commit events (platform kinds 5/6) into the main loop.
 */
#include <ibus.h>

static GThread *g_ime_thread;
static GMainContext *g_ime_context;
static GMainLoop *g_ime_loop;
static IBusBus *g_ime_bus;
static IBusInputContext *g_ime_ic;
static int g_ime_active = 0;
static int g_ime_ready = 0;
static int g_ime_started = 0;
static pthread_mutex_t g_ime_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_ime_ready_cond = PTHREAD_COND_INITIALIZER;

static int sgp_ime_cursor_bytes(const char *text, guint cursor_chars) {
  if (text == 0) return 0;
  guint seen = 0;
  int bytes = 0;
  while (text[bytes] != 0) {
    if ((((unsigned char)text[bytes]) & 0xC0) != 0x80) {
      if (seen >= cursor_chars) break;
      seen++;
    }
    bytes++;
  }
  return bytes;
}

static void sgp_ime_signal_preedit(IBusInputContext *context, IBusText *text,
    guint cursor_pos, gboolean visible, gpointer user_data) {
  (void)context; (void)user_data;
  const char *utf8 = text != 0 ? ibus_text_get_text(text) : "";
  if (utf8 == 0 || !visible) utf8 = "";
  int cursor = sgp_ime_cursor_bytes(utf8, cursor_pos);
  sgp_acc_queue_ime_event(5, utf8, cursor);
}

static void sgp_ime_signal_preedit_with_mode(IBusInputContext *context,
    IBusText *text, guint cursor_pos, gboolean visible, guint mode,
    gpointer user_data) {
  (void)mode;
  sgp_ime_signal_preedit(context, text, cursor_pos, visible, user_data);
}

static void sgp_ime_signal_commit(IBusInputContext *context, IBusText *text,
    gpointer user_data) {
  (void)context; (void)user_data;
  const char *utf8 = text != 0 ? ibus_text_get_text(text) : "";
  if (utf8 != 0 && utf8[0] != 0) sgp_acc_queue_ime_event(6, utf8, 0);
}

static void sgp_ime_signal_hide(IBusInputContext *context, gpointer user_data) {
  (void)context; (void)user_data;
  sgp_acc_queue_ime_event(5, "", 0);
}

static gpointer sgp_ime_thread_main(gpointer data) {
  (void)data;
  g_ime_context = g_main_context_new();
  g_main_context_push_thread_default(g_ime_context);
  g_ime_bus = ibus_bus_new();
  if (g_ime_bus != 0 && ibus_bus_is_connected(g_ime_bus)) {
    g_ime_ic = ibus_bus_create_input_context(g_ime_bus, "seed-gui");
    if (g_ime_ic != 0) {
      g_signal_connect(g_ime_ic, "commit-text",
        G_CALLBACK(sgp_ime_signal_commit), 0);
      g_signal_connect(g_ime_ic, "update-preedit-text",
        G_CALLBACK(sgp_ime_signal_preedit), 0);
      g_signal_connect(g_ime_ic, "update-preedit-text-with-mode",
        G_CALLBACK(sgp_ime_signal_preedit_with_mode), 0);
      g_signal_connect(g_ime_ic, "hide-preedit-text",
        G_CALLBACK(sgp_ime_signal_hide), 0);
      ibus_input_context_set_client_commit_preedit(g_ime_ic, FALSE);
      ibus_input_context_set_capabilities(g_ime_ic,
        IBUS_CAP_FOCUS | IBUS_CAP_PREEDIT_TEXT);
      ibus_input_context_focus_in(g_ime_ic);
      g_ime_active = 1;
    }
  }
  g_ime_loop = g_main_loop_new(g_ime_context, FALSE);
  pthread_mutex_lock(&g_ime_lock);
  g_ime_ready = 1;
  pthread_cond_broadcast(&g_ime_ready_cond);
  pthread_mutex_unlock(&g_ime_lock);
  g_main_loop_run(g_ime_loop);
  g_main_loop_unref(g_ime_loop);
  g_ime_loop = 0;
  if (g_ime_ic != 0) {
    ibus_input_context_focus_out(g_ime_ic);
    g_object_unref(g_ime_ic);
    g_ime_ic = 0;
  }
  if (g_ime_bus != 0) {
    g_object_unref(g_ime_bus);
    g_ime_bus = 0;
  }
  g_main_context_pop_thread_default(g_ime_context);
  g_main_context_unref(g_ime_context);
  g_ime_context = 0;
  return 0;
}

static int sgp_ime_autodetect(void) {
  const char *modifiers = getenv("XMODIFIERS");
  if (modifiers != 0 && strstr(modifiers, "@im=ibus") != 0) return 1;
  const char *address = getenv("IBUS_ADDRESS");
  if (address != 0 && address[0] != 0 &&
      (modifiers == 0 || strstr(modifiers, "@im=") == 0)) {
    return 1;
  }
  return 0;
}

static void sgp_ime_init(void) {
  if (g_ime_started) return;
  const char *mode = getenv("SEED_IME");
  int enabled = 0;
  if (mode != 0 && (strcmp(mode, "off") == 0 ||
                    strcmp(mode, "none") == 0)) return;
  if (mode != 0 && strcmp(mode, "ibus") == 0) enabled = 1;
  else if (mode == 0 || strcmp(mode, "auto") == 0) {
    enabled = sgp_ime_autodetect();
  }
  if (!enabled) return;
  g_ime_started = 1;
  ibus_init();
  g_ime_thread = g_thread_new("seed-ibus", sgp_ime_thread_main, 0);
  pthread_mutex_lock(&g_ime_lock);
  while (!g_ime_ready) pthread_cond_wait(&g_ime_ready_cond, &g_ime_lock);
  pthread_mutex_unlock(&g_ime_lock);
}

static void sgp_ime_shutdown(void) {
  if (!g_ime_started) return;
  g_ime_started = 0;
  g_ime_active = 0;
  if (g_ime_loop != 0) g_main_loop_quit(g_ime_loop);
  if (g_ime_thread != 0) {
    g_thread_join(g_ime_thread);
    g_ime_thread = 0;
  }
  pthread_mutex_lock(&g_ime_lock);
  g_ime_ready = 0;
  pthread_mutex_unlock(&g_ime_lock);
}

static pthread_mutex_t g_ime_call_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_ime_call_cond = PTHREAD_COND_INITIALIZER;
static guint32 g_ime_call_keyval;
static guint32 g_ime_call_keycode;
static guint32 g_ime_call_state;
static int g_ime_call_done;
static int g_ime_call_result;

static gboolean sgp_ime_process_key_cb(gpointer data) {
  (void)data;
  int result = 0;
  if (g_ime_ic != 0) {
    result = ibus_input_context_process_key_event(g_ime_ic,
      g_ime_call_keyval, g_ime_call_keycode, g_ime_call_state) ? 1 : 0;
  }
  pthread_mutex_lock(&g_ime_call_lock);
  g_ime_call_result = result;
  g_ime_call_done = 1;
  pthread_cond_broadcast(&g_ime_call_cond);
  pthread_mutex_unlock(&g_ime_call_lock);
  return G_SOURCE_REMOVE;
}

static int sgp_ime_process_key(uint64_t xid, unsigned long keysym,
                               unsigned int keycode, unsigned int state) {
  if (!g_ime_started || !g_ime_active || g_ime_ic == 0) return 0;
  if ((state & ControlMask) != 0) return 0;
  if (!sgp_acc_node_editable((int64_t)xid)) return 0;
  guint32 ibus_state = 0;
  if ((state & ShiftMask) != 0) ibus_state |= IBUS_SHIFT_MASK;
  if ((state & LockMask) != 0) ibus_state |= IBUS_LOCK_MASK;
  if ((state & Mod1Mask) != 0) ibus_state |= IBUS_MOD1_MASK;
  if ((state & Mod4Mask) != 0) ibus_state |= IBUS_MOD4_MASK;
  pthread_mutex_lock(&g_ime_call_lock);
  g_ime_call_keyval = (guint32)keysym;
  g_ime_call_keycode = (guint32)keycode;
  g_ime_call_state = ibus_state;
  g_ime_call_done = 0;
  g_main_context_invoke(g_ime_context, sgp_ime_process_key_cb, 0);
  while (!g_ime_call_done) pthread_cond_wait(&g_ime_call_cond, &g_ime_call_lock);
  int handled = g_ime_call_result;
  pthread_mutex_unlock(&g_ime_call_lock);
  return handled;
}
