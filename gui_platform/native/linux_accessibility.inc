/* linux_accessibility.inc — minimal AT-SPI2 D-Bus provider for native/linux.c.
 *
 * Exposes the X11 shim's native window tree on the accessibility bus using
 * org.a11y.atspi.Accessible/Action/Component/Application, so assistive clients
 * (libatspi/Orca) can inspect roles/labels/states and invoke button actions.
 * Kept in a separate include so linux.c remains readable; GIO owns D-Bus.
 */
#include <gio/gio.h>
#include <pthread.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/syscall.h>
#include <sys/types.h>

#define SGP_ACC_MAX_NODES 256
#define SGP_ACC_NAME_MAX 2048
#define SGP_ACC_DESC_MAX 2048
#define SGP_ACC_ROLE_MAX 32
#define SGP_ACC_TEXT_MAX 8192
#define SGP_ACC_LANGUAGE_MAX 64
#define SGP_ACC_MAX_SELECTIONS 4
#define SGP_ACC_CLIPBOARD_MAX 65536
#define SGP_ACC_MAX_TEXT_STYLES 32
#define SGP_ACC_STYLE_FAMILY_MAX 64
#define SGP_ACC_STYLE_NAME_MAX 64
#define SGP_ACC_MAX_ITEMS 64
#define SGP_ACC_ITEMS_BLOB_MAX 65536
#define SGP_ACC_MAX_RELATIONS 16

typedef struct SGPAccTextStyle {
  int start;
  int end;
  char family[SGP_ACC_STYLE_FAMILY_MAX];
  int size;
  int weight;
  char style[SGP_ACC_STYLE_NAME_MAX];
  int color;
  int background;
} SGPAccTextStyle;

typedef struct SGPAccNode {
  int active;
  int64_t xid;
  int64_t parent_xid;
  int is_top;
  char role[SGP_ACC_ROLE_MAX];
  char name[SGP_ACC_NAME_MAX];
  char description[SGP_ACC_DESC_MAX];
  char language[SGP_ACC_LANGUAGE_MAX];
  int state_flags;
  int window_active;
  int actions;
  int x, y, width, height;
  char text[SGP_ACC_TEXT_MAX];
  int text_length;
  int caret;
  int scroll_top;
  int scroll_left;
  int selection_count;
  int selection_start[SGP_ACC_MAX_SELECTIONS];
  int selection_end[SGP_ACC_MAX_SELECTIONS];
  SGPAccTextStyle styles[SGP_ACC_MAX_TEXT_STYLES];
  int style_count;
  int item_index;
  int items_initialized;
  int item_selected;
  int64_t item_selected_mask;
  int relation_count;
  int relation_types[SGP_ACC_MAX_RELATIONS];
  int64_t relation_targets[SGP_ACC_MAX_RELATIONS];
} SGPAccNode;

typedef struct SGPAccObject {
  int index;
} SGPAccObject;

typedef struct SGPAccEvent {
  int kind;
  int64_t window;
  int x;
  int y;
  int character;
  char text[SGP_ACC_TEXT_MAX];
  int cursor;
} SGPAccEvent;

static char g_acc_event_text[SGP_ACC_TEXT_MAX];
static int g_acc_event_cursor = 0;

typedef struct SGPAccClipboardRequest {
  int pending;
  int kind;
  int done;
  int result;
  int length;
  int out_length;
  char text[SGP_ACC_CLIPBOARD_MAX];
  char out[SGP_ACC_CLIPBOARD_MAX];
} SGPAccClipboardRequest;
static SGPAccClipboardRequest g_acc_clipboard;
static pthread_cond_t g_acc_clipboard_cond = PTHREAD_COND_INITIALIZER;

int64_t sgp_clipboard_set(int64_t platform, const uint8_t *text,
                          int64_t length);
int64_t sgp_clipboard_get(int64_t platform, uint8_t *out, int64_t capacity);

static SGPAccNode g_acc_nodes[SGP_ACC_MAX_NODES];
static SGPAccObject g_acc_root_object = { -1 };
static SGPAccObject g_acc_node_objects[SGP_ACC_MAX_NODES];
static pthread_mutex_t g_acc_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_acc_ready_cond = PTHREAD_COND_INITIALIZER;
static int g_acc_ready = 0;
static int g_acc_initialized = 0;
static pid_t g_acc_main_tid;
static GThread *g_acc_thread;

static GMainContext *g_acc_context;
static GMainLoop *g_acc_loop;
static GDBusConnection *g_acc_conn;
static GBusType g_acc_bus_type = G_BUS_TYPE_SESSION;
static GDBusNodeInfo *g_acc_info;
static char *g_acc_bus_name;
static int g_acc_app_id;

static SGPAccEvent g_acc_events[256];
static int g_acc_event_head;
static int g_acc_event_count;
static int g_acc_wakeup[2] = { -1, -1 };

static const char g_acc_xml[] =
  "<node>"
  "<interface name='org.a11y.atspi.Accessible'>"
  "  <property name='version' type='u' access='read'/>"
  "  <property name='Name' type='s' access='read'/>"
  "  <property name='Description' type='s' access='read'/>"
  "  <property name='Parent' type='(so)' access='read'/>"
  "  <property name='ChildCount' type='i' access='read'/>"
  "  <property name='Locale' type='s' access='read'/>"
  "  <property name='AccessibleId' type='s' access='read'/>"
  "  <property name='HelpText' type='s' access='read'/>"
  "  <method name='GetChildAtIndex'><arg direction='in' name='index' type='i'/><arg direction='out' type='(so)'/></method>"
  "  <method name='GetChildren'><arg direction='out' type='a(so)'/></method>"
  "  <method name='GetIndexInParent'><arg direction='out' type='i'/></method>"
  "  <method name='GetRelationSet'><arg direction='out' type='a(ua(so))'/></method>"
  "  <method name='GetRole'><arg direction='out' type='u'/></method>"
  "  <method name='GetRoleName'><arg direction='out' type='s'/></method>"
  "  <method name='GetLocalizedRoleName'><arg direction='out' type='s'/></method>"
  "  <method name='GetState'><arg direction='out' type='au'/></method>"
  "  <method name='GetAttributes'><arg direction='out' type='a{ss}'/></method>"
  "  <method name='GetApplication'><arg direction='out' type='(so)'/></method>"
  "  <method name='GetInterfaces'><arg direction='out' type='as'/></method>"
  "</interface>"
  "<interface name='org.a11y.atspi.Application'>"
  "  <property name='ToolkitName' type='s' access='read'/>"
  "  <property name='Version' type='s' access='read'/>"
  "  <property name='ToolkitVersion' type='s' access='read'/>"
  "  <property name='AtspiVersion' type='s' access='read'/>"
  "  <property name='InterfaceVersion' type='u' access='read'/>"
  "  <property name='Id' type='i' access='readwrite'/>"
  "  <method name='GetLocale'><arg direction='in' name='lctype' type='u'/><arg direction='out' type='s'/></method>"
  "  <method name='GetApplicationBusAddress'><arg direction='out' type='s'/></method>"
  "</interface>"
  "<interface name='org.a11y.atspi.Socket'>"
  "  <property name='version' type='u' access='read'/>"
  "  <method name='Embed'><arg direction='in' name='plug' type='(so)'/><arg direction='out' name='socket' type='(so)'/></method>"
  "  <method name='Unembed'><arg direction='in' name='plug' type='(so)'/></method>"
  "  <method name='Embedded'><arg direction='in' name='path' type='s'/></method>"
  "</interface>"
  "<interface name='org.a11y.atspi.Action'>"
  "  <property name='version' type='u' access='read'/>"
  "  <property name='NActions' type='i' access='read'/>"
  "  <method name='GetDescription'><arg direction='in' name='index' type='i'/><arg direction='out' type='s'/></method>"
  "  <method name='GetName'><arg direction='in' name='index' type='i'/><arg direction='out' type='s'/></method>"
  "  <method name='GetLocalizedName'><arg direction='in' name='index' type='i'/><arg direction='out' type='s'/></method>"
  "  <method name='GetKeyBinding'><arg direction='in' name='index' type='i'/><arg direction='out' type='s'/></method>"
  "  <method name='GetActions'><arg direction='out' type='a(sss)'/></method>"
  "  <method name='DoAction'><arg direction='in' name='index' type='i'/><arg direction='out' type='b'/></method>"
  "</interface>"
  "<interface name='org.a11y.atspi.Component'>"
  "  <property name='version' type='u' access='read'/>"
  "  <method name='Contains'><arg direction='in' type='i'/><arg direction='in' type='i'/><arg direction='in' type='u'/><arg direction='out' type='b'/></method>"
  "  <method name='GetAccessibleAtPoint'><arg direction='in' type='i'/><arg direction='in' type='i'/><arg direction='in' type='u'/><arg direction='out' type='(so)'/></method>"
  "  <method name='GetExtents'><arg direction='in' type='u'/><arg direction='out' type='(iiii)'/></method>"
  "  <method name='GetPosition'><arg direction='in' type='u'/><arg direction='out' type='i'/><arg direction='out' type='i'/></method>"
  "  <method name='GetSize'><arg direction='out' type='i'/><arg direction='out' type='i'/></method>"
  "  <method name='GetLayer'><arg direction='out' type='u'/></method>"
  "  <method name='GetMDIZOrder'><arg direction='out' type='n'/></method>"
  "  <method name='GrabFocus'><arg direction='out' type='b'/></method>"
  "  <method name='GetAlpha'><arg direction='out' type='d'/></method>"
  "  <method name='SetExtents'><arg direction='in' type='i'/><arg direction='in' type='i'/><arg direction='in' type='i'/><arg direction='in' type='i'/><arg direction='in' type='u'/><arg direction='out' type='b'/></method>"
  "  <method name='SetPosition'><arg direction='in' type='i'/><arg direction='in' type='i'/><arg direction='in' type='u'/><arg direction='out' type='b'/></method>"
  "  <method name='SetSize'><arg direction='in' type='i'/><arg direction='in' type='i'/><arg direction='out' type='b'/></method>"
  "  <method name='ScrollTo'><arg direction='in' type='u'/><arg direction='out' type='b'/></method>"
  "  <method name='ScrollToPoint'><arg direction='in' type='u'/><arg direction='in' type='i'/><arg direction='in' type='i'/><arg direction='out' type='b'/></method>"
  "</interface>"
  "<interface name='org.a11y.atspi.Text'>"
  "  <property name='version' type='u' access='read'/>"
  "  <property name='CharacterCount' type='i' access='read'/>"
  "  <property name='CaretOffset' type='i' access='read'/>"
  "  <method name='GetStringAtOffset'><arg direction='in' name='offset' type='i'/><arg direction='in' name='granularity' type='u'/><arg direction='out' type='s'/><arg direction='out' name='startOffset' type='i'/><arg direction='out' name='endOffset' type='i'/></method>"
  "  <method name='GetText'><arg direction='in' name='startOffset' type='i'/><arg direction='in' name='endOffset' type='i'/><arg direction='out' type='s'/></method>"
  "  <method name='SetCaretOffset'><arg direction='in' name='offset' type='i'/><arg direction='out' type='b'/></method>"
  "  <method name='GetTextBeforeOffset'><arg direction='in' name='offset' type='i'/><arg direction='in' name='type' type='u'/><arg direction='out' type='s'/><arg direction='out' name='startOffset' type='i'/><arg direction='out' name='endOffset' type='i'/></method>"
  "  <method name='GetTextAtOffset'><arg direction='in' name='offset' type='i'/><arg direction='in' name='type' type='u'/><arg direction='out' type='s'/><arg direction='out' name='startOffset' type='i'/><arg direction='out' name='endOffset' type='i'/></method>"
  "  <method name='GetTextAfterOffset'><arg direction='in' name='offset' type='i'/><arg direction='in' name='type' type='u'/><arg direction='out' type='s'/><arg direction='out' name='startOffset' type='i'/><arg direction='out' name='endOffset' type='i'/></method>"
  "  <method name='GetCharacterAtOffset'><arg direction='in' name='offset' type='i'/><arg direction='out' type='i'/></method>"
  "  <method name='GetAttributeValue'><arg direction='in' name='offset' type='i'/><arg direction='in' name='attributeName' type='s'/><arg direction='out' type='s'/></method>"
  "  <method name='GetAttributes'><arg direction='in' name='offset' type='i'/><arg direction='out' type='a{ss}'/><arg direction='out' name='startOffset' type='i'/><arg direction='out' name='endOffset' type='i'/></method>"
  "  <method name='GetDefaultAttributes'><arg direction='out' type='a{ss}'/></method>"
  "  <method name='GetCharacterExtents'><arg direction='in' name='offset' type='i'/><arg direction='in' name='coordType' type='u'/><arg direction='out' name='x' type='i'/><arg direction='out' name='y' type='i'/><arg direction='out' name='width' type='i'/><arg direction='out' name='height' type='i'/></method>"
  "  <method name='GetOffsetAtPoint'><arg direction='in' name='x' type='i'/><arg direction='in' name='y' type='i'/><arg direction='in' name='coordType' type='u'/><arg direction='out' type='i'/></method>"
  "  <method name='GetNSelections'><arg direction='out' type='i'/></method>"
  "  <method name='GetSelection'><arg direction='in' name='selectionNum' type='i'/><arg direction='out' name='startOffset' type='i'/><arg direction='out' name='endOffset' type='i'/></method>"
  "  <method name='AddSelection'><arg direction='in' name='startOffset' type='i'/><arg direction='in' name='endOffset' type='i'/><arg direction='out' type='b'/></method>"
  "  <method name='RemoveSelection'><arg direction='in' name='selectionNum' type='i'/><arg direction='out' type='b'/></method>"
  "  <method name='SetSelection'><arg direction='in' name='selectionNum' type='i'/><arg direction='in' name='startOffset' type='i'/><arg direction='in' name='endOffset' type='i'/><arg direction='out' type='b'/></method>"
  "  <method name='GetRangeExtents'><arg direction='in' name='startOffset' type='i'/><arg direction='in' name='endOffset' type='i'/><arg direction='in' name='coordType' type='u'/><arg direction='out' name='x' type='i'/><arg direction='out' name='y' type='i'/><arg direction='out' name='width' type='i'/><arg direction='out' name='height' type='i'/></method>"
  "  <method name='GetBoundedRanges'><arg direction='in' name='x' type='i'/><arg direction='in' name='y' type='i'/><arg direction='in' name='width' type='i'/><arg direction='in' name='height' type='i'/><arg direction='in' name='coordType' type='u'/><arg direction='in' name='xClipType' type='u'/><arg direction='in' name='yClipType' type='u'/><arg direction='out' type='a(iisv)'/></method>"
  "  <method name='GetAttributeRun'><arg direction='in' name='offset' type='i'/><arg direction='in' name='includeDefaults' type='b'/><arg direction='out' type='a{ss}'/><arg direction='out' name='startOffset' type='i'/><arg direction='out' name='endOffset' type='i'/></method>"
  "  <method name='GetDefaultAttributeSet'><arg direction='out' type='a{ss}'/></method>"
  "  <method name='ScrollSubstringTo'><arg direction='in' name='startOffset' type='i'/><arg direction='in' name='endOffset' type='i'/><arg direction='in' name='type' type='u'/><arg direction='out' type='b'/></method>"
  "  <method name='ScrollSubstringToPoint'><arg direction='in' name='startOffset' type='i'/><arg direction='in' name='endOffset' type='i'/><arg direction='in' name='coordType' type='u'/><arg direction='in' name='x' type='i'/><arg direction='in' name='y' type='i'/><arg direction='out' type='b'/></method>"
  "</interface>"
  "<interface name='org.a11y.atspi.EditableText'>"
  "  <property name='version' type='u' access='read'/>"
  "  <method name='SetTextContents'><arg direction='in' name='newContents' type='s'/><arg direction='out' type='b'/></method>"
  "  <method name='InsertText'><arg direction='in' name='position' type='i'/><arg direction='in' name='text' type='s'/><arg direction='in' name='length' type='i'/><arg direction='out' type='b'/></method>"
  "  <method name='CopyText'><arg direction='in' name='startPos' type='i'/><arg direction='in' name='endPos' type='i'/></method>"
  "  <method name='CutText'><arg direction='in' name='startPos' type='i'/><arg direction='in' name='endPos' type='i'/><arg direction='out' type='b'/></method>"
  "  <method name='DeleteText'><arg direction='in' name='startPos' type='i'/><arg direction='in' name='endPos' type='i'/><arg direction='out' type='b'/></method>"
  "  <method name='PasteText'><arg direction='in' name='position' type='i'/><arg direction='out' type='b'/></method>"
  "</interface>"
  "<interface name='org.a11y.atspi.Selection'>"
  "  <property name='version' type='u' access='read'/>"
  "  <property name='NSelectedChildren' type='i' access='read'/>"
  "  <method name='GetNSelectedChildren'><arg direction='out' type='i'/></method>"
  "  <method name='GetSelectedChild'><arg direction='in' name='selectedChildIndex' type='i'/><arg direction='out' type='(so)'/></method>"
  "  <method name='SelectChild'><arg direction='in' name='childIndex' type='i'/><arg direction='out' type='b'/></method>"
  "  <method name='IsChildSelected'><arg direction='in' name='childIndex' type='i'/><arg direction='out' type='b'/></method>"
  "  <method name='ClearSelection'><arg direction='out' type='b'/></method>"
  "  <method name='SelectAll'><arg direction='out' type='b'/></method>"
  "</interface>"
  "<interface name='org.a11y.atspi.Cache'>"
  "  <property name='version' type='u' access='read'/>"
  "  <method name='GetItems'><arg direction='out' name='nodes' type='a((so)(so)(so)iiassusau)'/></method>"
  "</interface>"
  "</node>";

static SGPAccNode *sgp_acc_node_for_xid_locked(int64_t xid) {
  for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
    if (g_acc_nodes[i].active && g_acc_nodes[i].xid == xid) return &g_acc_nodes[i];
  }
  return 0;
}

static SGPAccNode *sgp_acc_node_for_object(SGPAccObject *object) {
  if (object == 0 || object->index < 0 ||
      object->index >= SGP_ACC_MAX_NODES) return 0;
  return &g_acc_nodes[object->index];
}

static int sgp_acc_copy_text(char *dst, size_t capacity, const char *src,
                             size_t length) {
  if (capacity == 0) return -1;
  if (src == 0) { dst[0] = 0; return 0; }
  if (length >= capacity) length = capacity - 1;
  if (length > 0) memcpy(dst, src, length);
  dst[length] = 0;
  return 0;
}

static int sgp_acc_utf8_count(const char *text, int length) {
  int count = 0;
  for (int i = 0; i < length; i++) {
    if ((((unsigned char)text[i]) & 0xC0) != 0x80) count++;
  }
  return count;
}

static int sgp_acc_utf8_byte_offset(const char *text, int length,
                                    int char_offset) {
  if (char_offset <= 0) return 0;
  int seen = 0;
  for (int i = 0; i < length; i++) {
    if ((((unsigned char)text[i]) & 0xC0) != 0x80) {
      if (seen == char_offset) return i;
      seen++;
    }
  }
  return length;
}

static uint32_t sgp_acc_utf8_decode(const unsigned char *text, int length,
                                    int *consumed) {
  if (length <= 0) { *consumed = 0; return 0; }
  unsigned char c = text[0];
  if (c < 0x80) { *consumed = 1; return c; }
  if ((c & 0xE0) == 0xC0 && length >= 2) {
    *consumed = 2;
    return ((uint32_t)(c & 0x1F) << 6) | (text[1] & 0x3F);
  }
  if ((c & 0xF0) == 0xE0 && length >= 3) {
    *consumed = 3;
    return ((uint32_t)(c & 0x0F) << 12) |
      ((uint32_t)(text[1] & 0x3F) << 6) | (text[2] & 0x3F);
  }
  if ((c & 0xF8) == 0xF0 && length >= 4) {
    *consumed = 4;
    return ((uint32_t)(c & 0x07) << 18) |
      ((uint32_t)(text[1] & 0x3F) << 12) |
      ((uint32_t)(text[2] & 0x3F) << 6) | (text[3] & 0x3F);
  }
  *consumed = 1;
  return c;
}

static int sgp_acc_is_text_role(const SGPAccNode *node) {
  if (node == 0) return 0;
  return strcmp(node->role, "textbox") == 0 ||
         strcmp(node->role, "password") == 0;
}

static int sgp_acc_is_editable_node(const SGPAccNode *node) {
  return node != 0 && strcmp(node->role, "textbox") == 0 &&
    (node->state_flags & 8) != 0;
}

static void sgp_acc_emit_event(int index, const char *member,
    const char *detail, int a, int b, const char *text) {
  if (g_acc_conn == 0) return;
  char path[256];
  snprintf(path, sizeof(path), "/org/a11y/atspi/accessible/seed_%d", index);
  GVariantBuilder props;
  g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
  GVariant *dict = g_variant_builder_end(&props);
  GVariant *args[5];
  args[0] = g_variant_new_string(detail != 0 ? detail : "");
  args[1] = g_variant_new_int32(a);
  args[2] = g_variant_new_int32(b);
  args[3] = g_variant_new_variant(g_variant_new_string(text != 0 ? text : ""));
  args[4] = dict;
  GVariant *tuple = g_variant_new_tuple(args, 5);
  g_variant_ref_sink(tuple);
  g_dbus_connection_emit_signal(g_acc_conn, 0, path,
    "org.a11y.atspi.Event.Object", member, tuple, 0);
  g_variant_unref(tuple);
}

static void sgp_acc_wakeup_main(void) {
  if (g_acc_wakeup[1] >= 0) {
    char byte = 1;
    ssize_t ignored = write(g_acc_wakeup[1], &byte, 1);
    (void)ignored;
  }
}

static int sgp_acc_queue_event(int kind, int64_t window, int x, int y,
                               int character) {
  int queued = 0;
  pthread_mutex_lock(&g_acc_lock);
  if (g_acc_event_count < 256) {
    int index = (g_acc_event_head + g_acc_event_count) % 256;
    g_acc_events[index].kind = kind;
    g_acc_events[index].window = window;
    g_acc_events[index].x = x;
    g_acc_events[index].y = y;
    g_acc_events[index].character = character;
    g_acc_events[index].text[0] = 0;
    g_acc_events[index].cursor = 0;
    g_acc_event_count++;
    queued = 1;
  }
  pthread_mutex_unlock(&g_acc_lock);
  if (queued) sgp_acc_wakeup_main();
  return queued;
}

static int sgp_acc_event_capacity(void) {
  int capacity = 0;
  pthread_mutex_lock(&g_acc_lock);
  capacity = 256 - g_acc_event_count;
  pthread_mutex_unlock(&g_acc_lock);
  return capacity;
}

int sgp_acc_pop_event(int *kind, int64_t *window, int *x, int *y,
                      int *character) {
  int found = 0;
  pthread_mutex_lock(&g_acc_lock);
  if (g_acc_event_count > 0) {
    SGPAccEvent *event = &g_acc_events[g_acc_event_head];
    g_acc_event_head = (g_acc_event_head + 1) % 256;
    g_acc_event_count--;
    *kind = event->kind;
    *window = event->window;
    *x = event->x;
    *y = event->y;
    *character = event->character;
    memcpy(g_acc_event_text, event->text, sizeof(g_acc_event_text));
    g_acc_event_text[sizeof(g_acc_event_text) - 1] = 0;
    g_acc_event_cursor = event->cursor;
    found = 1;
  }
  pthread_mutex_unlock(&g_acc_lock);
  return found;
}

static int sgp_acc_queue_text_event(int window, const char *text,
                                    int length, int cursor) {
  if (text == 0 || length < 0 || length >= SGP_ACC_TEXT_MAX) return 0;
  int queued = 0;
  pthread_mutex_lock(&g_acc_lock);
  if (g_acc_event_count < 256) {
    int index = (g_acc_event_head + g_acc_event_count) % 256;
    memset(&g_acc_events[index], 0, sizeof(g_acc_events[index]));
    g_acc_events[index].kind = 9;
    g_acc_events[index].window = window;
    memcpy(g_acc_events[index].text, text, (size_t)length);
    g_acc_events[index].text[length] = 0;
    g_acc_events[index].cursor = cursor;
    g_acc_event_count++;
    queued = 1;
  }
  pthread_mutex_unlock(&g_acc_lock);
  if (queued) sgp_acc_wakeup_main();
  return queued;
}

int sgp_acc_queue_ime_event(int kind, const char *text, int cursor) {
  int queued = 0;
  pthread_mutex_lock(&g_acc_lock);
  if (g_acc_event_count < 256) {
    int index = (g_acc_event_head + g_acc_event_count) % 256;
    memset(&g_acc_events[index], 0, sizeof(g_acc_events[index]));
    g_acc_events[index].kind = kind;
    g_acc_events[index].window = 0;
    if (text != 0) {
      size_t len = strlen(text);
      if (len >= sizeof(g_acc_events[index].text)) {
        len = sizeof(g_acc_events[index].text) - 1;
      }
      memcpy(g_acc_events[index].text, text, len);
      g_acc_events[index].text[len] = 0;
    }
    g_acc_events[index].cursor = cursor;
    g_acc_event_count++;
    queued = 1;
  }
  pthread_mutex_unlock(&g_acc_lock);
  if (queued) sgp_acc_wakeup_main();
  return queued;
}

const char *sgp_acc_event_text(void) { return g_acc_event_text; }
int sgp_acc_event_cursor(void) { return g_acc_event_cursor; }

int sgp_acc_node_editable(int64_t xid) {
  int editable = 0;
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = sgp_acc_node_for_xid_locked(xid);
  if (node != 0) {
    editable = (strcmp(node->role, "textbox") == 0 ||
      strcmp(node->role, "password") == 0) && (node->state_flags & 8) != 0;
  }
  pthread_mutex_unlock(&g_acc_lock);
  return editable;
}

int sgp_acc_wakeup_fd(void) { return g_acc_wakeup[0]; }

void sgp_acc_service_clipboard(int64_t platform) {
  if (platform == 0) return;
  int kind = 0;
  int length = 0;
  char text[SGP_ACC_CLIPBOARD_MAX];
  pthread_mutex_lock(&g_acc_lock);
  if (!g_acc_clipboard.pending || g_acc_clipboard.kind == 0) {
    pthread_mutex_unlock(&g_acc_lock);
    return;
  }
  kind = g_acc_clipboard.kind;
  length = g_acc_clipboard.length;
  if (length > 0) memcpy(text, g_acc_clipboard.text, (size_t)length);
  g_acc_clipboard.kind = 0;
  pthread_mutex_unlock(&g_acc_lock);
  int result = -1;
  int out_length = 0;
  char out[SGP_ACC_CLIPBOARD_MAX];
  if (kind == 1) {
    result = (int)sgp_clipboard_set(platform, (const uint8_t *)text, length);
  } else if (kind == 2) {
    int64_t got = sgp_clipboard_get(platform, (uint8_t *)out,
      SGP_ACC_CLIPBOARD_MAX);
    if (got >= 0) {
      result = 0;
      out_length = (int)got;
    }
  }
  pthread_mutex_lock(&g_acc_lock);
  g_acc_clipboard.result = result;
  g_acc_clipboard.out_length = out_length;
  if (out_length > 0)
    memcpy(g_acc_clipboard.out, out, (size_t)out_length);
  g_acc_clipboard.done = 1;
  pthread_cond_broadcast(&g_acc_clipboard_cond);
  pthread_mutex_unlock(&g_acc_lock);
}

static int sgp_acc_clipboard_request(int kind, const char *text, int length,
    char *out, int out_capacity, int *out_length) {
  if (length < 0) length = 0;
  if (length > SGP_ACC_CLIPBOARD_MAX) return 0;
  pthread_mutex_lock(&g_acc_lock);
  if (g_acc_clipboard.pending) {
    pthread_mutex_unlock(&g_acc_lock);
    return 0;
  }
  g_acc_clipboard.pending = 1;
  g_acc_clipboard.kind = kind;
  g_acc_clipboard.done = 0;
  g_acc_clipboard.result = -1;
  g_acc_clipboard.length = length;
  g_acc_clipboard.out_length = 0;
  if (length > 0 && text != 0)
    memcpy(g_acc_clipboard.text, text, (size_t)length);
  pthread_mutex_unlock(&g_acc_lock);
  sgp_acc_wakeup_main();
  struct timespec timeout;
  clock_gettime(CLOCK_REALTIME, &timeout);
  timeout.tv_sec += 3;
  int completed = 0;
  pthread_mutex_lock(&g_acc_lock);
  while (!g_acc_clipboard.done) {
    int wait_result = pthread_cond_timedwait(&g_acc_clipboard_cond,
      &g_acc_lock, &timeout);
    if (wait_result == ETIMEDOUT) break;
  }
  completed = g_acc_clipboard.done;
  int result = g_acc_clipboard.result;
  int got = g_acc_clipboard.out_length;
  if (completed && result == 0 && kind == 2 && out != 0 && got >= 0) {
    if (got > out_capacity) got = out_capacity;
    if (got > 0) memcpy(out, g_acc_clipboard.out, (size_t)got);
    if (out_length != 0) *out_length = got;
  }
  g_acc_clipboard.pending = 0;
  g_acc_clipboard.kind = 0;
  g_acc_clipboard.done = 0;
  pthread_mutex_unlock(&g_acc_lock);
  return completed && result == 0 ? 1 : 0;
}

static uint32_t sgp_acc_role_number(const SGPAccNode *node) {
  if (node == 0) return 75; /* application */
  if (node->is_top) return 23; /* frame */
  if (strcmp(node->role, "button") == 0) return 43;
  if (strcmp(node->role, "textbox") == 0) return 79; /* entry */
  if (strcmp(node->role, "password") == 0) return 40;
  if (strcmp(node->role, "list") == 0) return 31;
  if (strcmp(node->role, "list-item") == 0) return 32;
  if (strcmp(node->role, "tablist") == 0) return 38;
  if (strcmp(node->role, "label") == 0) return 29;
  if (strcmp(node->role, "status") == 0) return 54;
  if (strcmp(node->role, "image") == 0) return 27;
  if (strcmp(node->role, "panel") == 0) return 39;
  return 67; /* unknown */
}

static const char *sgp_acc_role_name(const SGPAccNode *node) {
  if (node == 0) return "application";
  if (node->is_top) return "frame";
  if (strcmp(node->role, "list-item") == 0) return "list item";
  if (node->role[0] != 0) return node->role;
  return "panel";
}

static const char *sgp_acc_attribute_class(const SGPAccNode *node) {
  if (node == 0) return "SeedApplication";
  if (node->is_top) return "SeedWindow";
  if (strcmp(node->role, "button") == 0) return "SeedButton";
  if (strcmp(node->role, "textbox") == 0) return "SeedText";
  if (strcmp(node->role, "password") == 0) return "SeedPassword";
  if (strcmp(node->role, "label") == 0) return "SeedLabel";
  if (strcmp(node->role, "status") == 0) return "SeedStatus";
  if (strcmp(node->role, "list") == 0) return "SeedList";
  if (strcmp(node->role, "list-item") == 0) return "SeedListItem";
  if (strcmp(node->role, "tablist") == 0) return "SeedTabList";
  if (strcmp(node->role, "tab") == 0) return "SeedTab";
  if (strcmp(node->role, "image") == 0) return "SeedImage";
  if (strcmp(node->role, "panel") == 0) return "SeedPanel";
  return "SeedWidget";
}

static int sgp_acc_child_count_locked(const SGPAccNode *parent) {
  int count = 0;
  int64_t parent_xid = parent == 0 ? 0 : parent->xid;
  for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
    SGPAccNode *node = &g_acc_nodes[i];
    if (!node->active) continue;
    if ((node->state_flags & 4) == 0) continue;
    if (parent == 0) {
      if (node->is_top) count++;
    } else if (!node->is_top && node->parent_xid == parent_xid) {
      count++;
    }
  }
  return count;
}

static char *sgp_acc_path(char *buffer, size_t capacity, SGPAccObject *object) {
  if (object == 0 || object->index < 0) {
    snprintf(buffer, capacity, "/org/a11y/atspi/accessible/root");
  } else {
    snprintf(buffer, capacity, "/org/a11y/atspi/accessible/seed_%d",
      object->index);
  }
  return buffer;
}

static int sgp_acc_parent_slot_locked(SGPAccNode *node) {
  if (node == 0) return -1;
  if (node->is_top) return -1;
  for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
    SGPAccNode *candidate = &g_acc_nodes[i];
    if (candidate->active && candidate->xid == node->parent_xid) return i;
  }
  return -1;
}

static GVariant *sgp_acc_parent_ref_locked(SGPAccNode *node) {
  char path[256];
  if (node == 0 || node->is_top || sgp_acc_parent_slot_locked(node) < 0) {
    return g_variant_new("(so)", g_acc_bus_name ? g_acc_bus_name : "",
      "/org/a11y/atspi/accessible/root");
  }
  int parent = sgp_acc_parent_slot_locked(node);
  SGPAccObject object = { parent };
  sgp_acc_path(path, sizeof(path), &object);
  return g_variant_new("(so)", g_acc_bus_name ? g_acc_bus_name : "", path);
}

static int sgp_acc_top_slot_locked(SGPAccNode *node) {
  while (node != 0 && !node->is_top) {
    int parent = sgp_acc_parent_slot_locked(node);
    if (parent < 0) return -1;
    node = &g_acc_nodes[parent];
  }
  if (node == 0) return -1;
  return (int)(node - g_acc_nodes);
}

int sgp_acc_xid_same_top(int64_t first_xid, int64_t second_xid) {
  int same = 0;
  pthread_mutex_lock(&g_acc_lock);
  int first = sgp_acc_top_slot_locked(
    sgp_acc_node_for_xid_locked(first_xid));
  int second = sgp_acc_top_slot_locked(
    sgp_acc_node_for_xid_locked(second_xid));
  same = first >= 0 && first == second;
  pthread_mutex_unlock(&g_acc_lock);
  return same;
}

static void sgp_acc_emit_state_value(int index, const char *detail,
                                     int value) {
  if (index < 0 || index >= SGP_ACC_MAX_NODES) return;
  sgp_acc_emit_event(index, "StateChanged", detail, value ? 1 : 0, 0, "");
}

void sgp_acc_node_active(int64_t xid, int active) {
  int changed_index = -1;
  int changed_value = 0;
  int cleared[SGP_ACC_MAX_NODES];
  int cleared_count = 0;
  pthread_mutex_lock(&g_acc_lock);
  int top = sgp_acc_top_slot_locked(sgp_acc_node_for_xid_locked(xid));
  if (top >= 0) {
    SGPAccNode *target = &g_acc_nodes[top];
    if (active) {
      for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
        SGPAccNode *candidate = &g_acc_nodes[i];
        if (i == top || !candidate->active || !candidate->is_top) continue;
        if (candidate->window_active) {
          candidate->window_active = 0;
          cleared[cleared_count++] = i;
        }
      }
      if (!target->window_active) {
        target->window_active = 1;
        changed_index = top;
        changed_value = 1;
      }
    } else if (target->window_active) {
      target->window_active = 0;
      changed_index = top;
      changed_value = 0;
    }
  }
  pthread_mutex_unlock(&g_acc_lock);
  for (int i = 0; i < cleared_count; i++) {
    sgp_acc_emit_state_value(cleared[i], "active", 0);
  }
  if (changed_index >= 0) {
    sgp_acc_emit_state_value(changed_index, "active", changed_value);
  }
}

static void sgp_acc_emit_state_changes(int index, int old_flags,
                                       int new_flags) {
  if ((old_flags & 1) != (new_flags & 1)) {
    sgp_acc_emit_state_value(index, "focusable", (new_flags & 1) != 0);
  }
  if ((old_flags & 2) != (new_flags & 2)) {
    sgp_acc_emit_state_value(index, "focused", (new_flags & 2) != 0);
  }
  if ((old_flags & 4) != (new_flags & 4)) {
    sgp_acc_emit_state_value(index, "showing", (new_flags & 4) != 0);
    sgp_acc_emit_state_value(index, "visible", (new_flags & 4) != 0);
  }
  if ((old_flags & 8) != (new_flags & 8)) {
    sgp_acc_emit_state_value(index, "editable", (new_flags & 8) != 0);
  }
  if ((old_flags & 16) != (new_flags & 16)) {
    sgp_acc_emit_state_value(index, "read-only", (new_flags & 16) != 0);
  }
  if ((old_flags & 32) != (new_flags & 32)) {
    sgp_acc_emit_state_value(index, "selectable", (new_flags & 32) != 0);
  }
  if ((old_flags & 64) != (new_flags & 64)) {
    int enabled = (new_flags & 64) == 0;
    sgp_acc_emit_state_value(index, "enabled", enabled);
    sgp_acc_emit_state_value(index, "sensitive", enabled);
  }
  if ((old_flags & 256) != (new_flags & 256)) {
    sgp_acc_emit_state_value(index, "checked", (new_flags & 256) != 0);
  }
  if ((old_flags & 512) != (new_flags & 512)) {
    sgp_acc_emit_state_value(index, "checkable", (new_flags & 512) != 0);
  }
}

static int sgp_acc_selected_child_count_locked(SGPAccNode *parent);

static GVariant *sgp_acc_get_property(GDBusConnection *connection,
    const gchar *sender, const gchar *object_path,
    const gchar *interface_name, const gchar *property_name, GError **error,
    gpointer user_data) {
  (void)connection; (void)sender; (void)object_path; (void)interface_name;
  (void)error;
  SGPAccObject *object = (SGPAccObject *)user_data;
  SGPAccNode *node = sgp_acc_node_for_object(object);
  if (strcmp(interface_name, "org.a11y.atspi.Application") == 0) {
    if (strcmp(property_name, "ToolkitName") == 0)
      return g_variant_new_string("Seed GUI");
    if (strcmp(property_name, "Version") == 0) return g_variant_new_string("0.1");
    if (strcmp(property_name, "ToolkitVersion") == 0)
      return g_variant_new_string("0.1");
    if (strcmp(property_name, "AtspiVersion") == 0)
      return g_variant_new_string("2.1");
    if (strcmp(property_name, "InterfaceVersion") == 0)
      return g_variant_new_uint32(1);
    if (strcmp(property_name, "Id") == 0) {
      pthread_mutex_lock(&g_acc_lock);
      int id = g_acc_app_id;
      pthread_mutex_unlock(&g_acc_lock);
      return g_variant_new_int32(id);
    }
    return 0;
  }
  pthread_mutex_lock(&g_acc_lock);
  if (strcmp(interface_name, "org.a11y.atspi.Cache") == 0 ||
      strcmp(interface_name, "org.a11y.atspi.EditableText") == 0) {
    GVariant *result = 0;
    if (strcmp(property_name, "version") == 0)
      result = g_variant_new_uint32(1);
    pthread_mutex_unlock(&g_acc_lock);
    return result;
  }
  if (strcmp(interface_name, "org.a11y.atspi.Text") == 0) {
    GVariant *result = 0;
    if (strcmp(property_name, "version") == 0)
      result = g_variant_new_uint32(1);
    else if (strcmp(property_name, "CharacterCount") == 0)
      result = g_variant_new_int32(node != 0 ?
        sgp_acc_utf8_count(node->text, node->text_length) : 0);
    else if (strcmp(property_name, "CaretOffset") == 0)
      result = g_variant_new_int32(node != 0 ? node->caret : 0);
    pthread_mutex_unlock(&g_acc_lock);
    return result;
  }
  if (strcmp(interface_name, "org.a11y.atspi.Action") == 0) {
    GVariant *result = 0;
    if (strcmp(property_name, "version") == 0)
      result = g_variant_new_uint32(1);
    else if (strcmp(property_name, "NActions") == 0)
      result = g_variant_new_int32(node != 0 && (node->actions & 2) != 0 ? 1 : 0);
    pthread_mutex_unlock(&g_acc_lock);
    return result;
  }
  if (strcmp(interface_name, "org.a11y.atspi.Selection") == 0) {
    GVariant *result = 0;
    if (strcmp(property_name, "version") == 0)
      result = g_variant_new_uint32(1);
    else if (strcmp(property_name, "NSelectedChildren") == 0)
      result = g_variant_new_int32(
        sgp_acc_selected_child_count_locked(node));
    pthread_mutex_unlock(&g_acc_lock);
    return result;
  }
  if (strcmp(interface_name, "org.a11y.atspi.Component") == 0 ||
      strcmp(interface_name, "org.a11y.atspi.Socket") == 0) {
    GVariant *result = 0;
    if (strcmp(property_name, "version") == 0) result = g_variant_new_uint32(1);
    pthread_mutex_unlock(&g_acc_lock);
    return result;
  }
  if (strcmp(interface_name, "org.a11y.atspi.Accessible") != 0) {
    pthread_mutex_unlock(&g_acc_lock);
    return 0;
  }
  GVariant *result = 0;
  if (strcmp(property_name, "version") == 0)
    result = g_variant_new_uint32(2);
  else if (strcmp(property_name, "Name") == 0)
    result = g_variant_new_string(node == 0 ? "Sprout" : node->name);
  else if (strcmp(property_name, "Description") == 0)
    result = g_variant_new_string(node == 0 ? "" : node->description);
  else if (strcmp(property_name, "Parent") == 0) {
    result = node == 0 ? g_variant_new("(so)", "", "/org/a11y/atspi/null") :
      sgp_acc_parent_ref_locked(node);
  } else if (strcmp(property_name, "ChildCount") == 0)
    result = g_variant_new_int32(sgp_acc_child_count_locked(node));
  else if (strcmp(property_name, "Locale") == 0)
    result = g_variant_new_string("C");
  else if (strcmp(property_name, "AccessibleId") == 0) {
    char id[64];
    if (node == 0) snprintf(id, sizeof(id), "seed-root");
    else snprintf(id, sizeof(id), "seed-%lld", (long long)node->xid);
    result = g_variant_new_string(id);
  } else if (strcmp(property_name, "HelpText") == 0)
    result = g_variant_new_string(node == 0 ? "" : node->description);
  pthread_mutex_unlock(&g_acc_lock);
  return result;
}

static gboolean sgp_acc_set_property(GDBusConnection *connection,
    const gchar *sender, const gchar *object_path,
    const gchar *interface_name, const gchar *property_name, GVariant *value,
    GError **error, gpointer user_data) {
  (void)connection; (void)sender; (void)object_path; (void)error;
  (void)user_data;
  if (strcmp(interface_name, "org.a11y.atspi.Application") == 0 &&
      strcmp(property_name, "Id") == 0 &&
      g_variant_is_of_type(value, G_VARIANT_TYPE_INT32)) {
    pthread_mutex_lock(&g_acc_lock);
    g_acc_app_id = g_variant_get_int32(value);
    pthread_mutex_unlock(&g_acc_lock);
    return TRUE;
  }
  return FALSE;
}

static void sgp_acc_return_one(GDBusMethodInvocation *invocation,
                               GVariant *arg) {
  g_dbus_method_invocation_return_value(invocation,
    g_variant_new_tuple(&arg, 1));
}

static void sgp_acc_build_children_locked(SGPAccNode *parent,
                                           GVariantBuilder *builder) {
  g_variant_builder_init(builder, G_VARIANT_TYPE("a(so)"));
  int64_t parent_xid = parent == 0 ? 0 : parent->xid;
  char path[256];
  for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
    SGPAccNode *node = &g_acc_nodes[i];
    if (!node->active || (node->state_flags & 4) == 0) continue;
    int match = 0;
    if (parent == 0) match = node->is_top;
    else match = !node->is_top && node->parent_xid == parent_xid;
    if (!match) continue;
    SGPAccObject object = { i };
    sgp_acc_path(path, sizeof(path), &object);
    g_variant_builder_add(builder, "(so)",
      g_acc_bus_name ? g_acc_bus_name : "", path);
  }
}

static void sgp_acc_node_coords_locked(SGPAccNode *node, guint32 coord_type,
                                       int *out_x, int *out_y) {
  int left = node != 0 ? node->x : 0;
  int top = node != 0 ? node->y : 0;
  if (node != 0 && (coord_type == 0 || coord_type == 1)) {
    SGPAccNode *ancestor = node->parent_xid != 0 ?
      sgp_acc_node_for_xid_locked(node->parent_xid) : 0;
    while (ancestor != 0) {
      if (coord_type == 0 || !ancestor->is_top) {
        left += ancestor->x;
        top += ancestor->y;
      }
      ancestor = ancestor->parent_xid != 0 ?
        sgp_acc_node_for_xid_locked(ancestor->parent_xid) : 0;
    }
  }
  if (out_x) *out_x = left;
  if (out_y) *out_y = top;
}

static int sgp_acc_clip_contains(int cmin, int cmax, int rmin, int rmax,
                                 guint32 clip) {
  if (cmax <= rmin || cmin >= rmax) return 0;
  if ((clip == 1 || clip == 3) && cmin < rmin) return 0;
  if ((clip == 2 || clip == 3) && cmax > rmax) return 0;
  return 1;
}

static int sgp_acc_build_states_locked(SGPAccNode *node, guint32 *states,
                                        int capacity, int is_root) {
  int count = 0;
  int disabled = node != 0 && (node->state_flags & 64) != 0;
  if (!disabled && count < capacity) states[count++] = 8;  /* ENABLED */
  if (!disabled && count < capacity) states[count++] = 24; /* SENSITIVE */
  if (is_root) {
    if (count < capacity) states[count++] = 25; /* SHOWING */
    if (count < capacity) states[count++] = 30; /* VISIBLE */
    return count;
  }
  if (node == 0) return count;
  if (node->window_active && count < capacity) states[count++] = 1; /* ACTIVE */
  if ((node->state_flags & 1) != 0 && count < capacity) states[count++] = 11; /* FOCUSABLE */
  if ((node->state_flags & 2) != 0 && count < capacity) states[count++] = 12; /* FOCUSED */
  if ((node->state_flags & 4) != 0) {
    if (count < capacity) states[count++] = 25; /* SHOWING */
    if (count < capacity) states[count++] = 30; /* VISIBLE */
  }
  if ((node->state_flags & 8) != 0 && count < capacity) states[count++] = 7; /* EDITABLE */
  if ((node->state_flags & 16) != 0 && count < capacity) states[count++] = 43;
  if ((node->state_flags & 32) != 0 && count < capacity) states[count++] = 22;
  if ((node->state_flags & 128) != 0 && count < capacity) states[count++] = 23;
  if ((node->state_flags & 256) != 0 && count < capacity) states[count++] = 4; /* CHECKED */
  if ((node->state_flags & 512) != 0 && count < capacity) states[count++] = 41; /* CHECKABLE */
  return count;
}

static uint32_t sgp_acc_utf8_char_at(const char *text, int length,
                                      int char_offset) {
  int byte = sgp_acc_utf8_byte_offset(text, length, char_offset);
  if (byte >= length) return 0xFFFFFFFFu;
  int consumed = 0;
  return sgp_acc_utf8_decode((const unsigned char *)text + byte,
    length - byte, &consumed);
}

static int sgp_acc_text_line_bounds_for(const char *text, int length,
                                        int wanted_line, int *out_start,
                                        int *out_len) {
  int line = 0;
  int cp = 0;
  int line_start = 0;
  int i = 0;
  while (i < length) {
    unsigned char c = (unsigned char)text[i];
    if (c == '\r' || c == '\n') {
      if (line == wanted_line) {
        *out_start = line_start;
        *out_len = cp - line_start;
        return 1;
      }
      if (c == '\r' && i + 1 < length && text[i + 1] == '\n') {
        cp++;
        i++;
      }
      cp++;
      i++;
      line++;
      line_start = cp;
      continue;
    }
    int consumed = 0;
    sgp_acc_utf8_decode((const unsigned char *)text + i, length - i,
      &consumed);
    if (consumed < 1) consumed = 1;
    i += consumed;
    cp++;
  }
  if (line == wanted_line) {
    *out_start = line_start;
    *out_len = cp - line_start;
    return 1;
  }
  return 0;
}

static int sgp_acc_text_line_count(const char *text, int length) {
  int line = 0;
  int start = 0;
  int len = 0;
  while (sgp_acc_text_line_bounds_for(text, length, line, &start, &len))
    line++;
  return line > 0 ? line : 1;
}

static void sgp_acc_text_offset_line_col(const char *text, int length,
    int offset, int *out_line, int *out_col) {
  if (offset < 0) offset = 0;
  int line = 0;
  for (;;) {
    int start = 0;
    int len = 0;
    if (!sgp_acc_text_line_bounds_for(text, length, line, &start, &len)) {
      *out_line = line;
      *out_col = 0;
      return;
    }
    if (offset <= start + len) {
      *out_line = line;
      *out_col = offset - start;
      return;
    }
    int next_start = 0;
    int next_len = 0;
    if (sgp_acc_text_line_bounds_for(text, length, line + 1, &next_start,
          &next_len) && offset < next_start) {
      *out_line = line;
      *out_col = len;
      return;
    }
    line++;
  }
}

static void sgp_acc_line_bounds(const char *text, int length, int char_offset,
                                int *out_start, int *out_end) {
  int count = sgp_acc_utf8_count(text, length);
  if (char_offset < 0) char_offset = 0;
  if (char_offset > count) char_offset = count;
  int start = char_offset;
  while (start > 0 && sgp_acc_utf8_char_at(text, length, start - 1) != 10) {
    start--;
  }
  int end = char_offset;
  while (end < count && sgp_acc_utf8_char_at(text, length, end) != 10) {
    end++;
  }
  *out_start = start;
  *out_end = end;
}

static int sgp_acc_cp_is_word(uint32_t cp) {
  if (cp == '_' || (cp >= '0' && cp <= '9') ||
      (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z')) return 1;
  return cp >= 0x80;
}

static void sgp_acc_word_bounds_for(const char *text, int length, int offset,
    int *out_start, int *out_end) {
  int count = sgp_acc_utf8_count(text, length);
  if (offset < 0) offset = 0;
  if (offset > count) offset = count;
  if (offset < count && sgp_acc_cp_is_word(sgp_acc_utf8_char_at(text, length,
        offset))) {
    int start = offset;
    int end = offset;
    while (start > 0 && sgp_acc_cp_is_word(sgp_acc_utf8_char_at(text, length,
          start - 1))) start--;
    while (end < count && sgp_acc_cp_is_word(sgp_acc_utf8_char_at(text, length,
          end))) end++;
    *out_start = start;
    *out_end = end;
    return;
  }
  int end = offset;
  while (end > 0 && !sgp_acc_cp_is_word(sgp_acc_utf8_char_at(text, length,
        end - 1))) end--;
  int start = end;
  while (start > 0 && sgp_acc_cp_is_word(sgp_acc_utf8_char_at(text, length,
        start - 1))) start--;
  *out_start = start;
  *out_end = end;
}

static void sgp_acc_sentence_bounds_for(const char *text, int length,
    int offset, int *out_start, int *out_end) {
  int count = sgp_acc_utf8_count(text, length);
  if (offset < 0) offset = 0;
  if (offset > count) offset = count;
  int prev_start = 0, prev_end = 0, have_prev = 0;
  int i = 0;
  while (i < count) {
    while (i < count) {
      uint32_t c = sgp_acc_utf8_char_at(text, length, i);
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') i++;
      else break;
    }
    if (i >= count) break;
    int start = i;
    int end = i;
    while (end < count) {
      uint32_t c = sgp_acc_utf8_char_at(text, length, end);
      if (c == '.' || c == '!' || c == '?') { end++; break; }
      if (c == '\r' || c == '\n') break;
      end++;
    }
    if (offset >= start && offset < end) {
      *out_start = start;
      *out_end = end;
      return;
    }
    if (end <= offset) {
      prev_start = start;
      prev_end = end;
      have_prev = 1;
    }
    i = end > start ? end : start + 1;
  }
  if (have_prev) {
    *out_start = prev_start;
    *out_end = prev_end;
  } else {
    *out_start = 0;
    *out_end = 0;
  }
}

static void sgp_acc_paragraph_bounds_for(const char *text, int length,
    int offset, int *out_start, int *out_end) {
  int count = sgp_acc_utf8_count(text, length);
  if (offset < 0) offset = 0;
  if (offset > count) offset = count;
  int best_start = 0, best_end = 0, have_best = 0;
  int i = 0;
  while (i <= count) {
    while (i < count && (sgp_acc_utf8_char_at(text, length, i) == '\r' ||
          sgp_acc_utf8_char_at(text, length, i) == '\n')) i++;
    if (i >= count) break;
    int start = i;
    int end = i;
    while (end < count) {
      uint32_t c = sgp_acc_utf8_char_at(text, length, end);
      if (c == '\r' || c == '\n') {
        int j = end + 1;
        if (c == '\r' && j < count &&
            sgp_acc_utf8_char_at(text, length, j) == '\n') j++;
        while (j < count) {
          uint32_t next = sgp_acc_utf8_char_at(text, length, j);
          if (next == ' ' || next == '\t') j++;
          else break;
        }
        if (j < count) {
          uint32_t next = sgp_acc_utf8_char_at(text, length, j);
          if (next == '\r' || next == '\n') break;
        }
      }
      end++;
    }
    if (offset >= start && offset < end) {
      *out_start = start;
      *out_end = end;
      return;
    }
    if (end <= offset) {
      best_start = start;
      best_end = end;
      have_best = 1;
    }
    if (end >= count) break;
    i = end;
    while (i < count && (sgp_acc_utf8_char_at(text, length, i) == '\r' ||
          sgp_acc_utf8_char_at(text, length, i) == '\n' ||
          sgp_acc_utf8_char_at(text, length, i) == ' ' ||
          sgp_acc_utf8_char_at(text, length, i) == '\t')) i++;
  }
  if (have_best) {
    *out_start = best_start;
    *out_end = best_end;
  } else {
    *out_start = 0;
    *out_end = 0;
  }
}

static void sgp_acc_boundary_add(int *out, int *count, int value) {
  if (*count == 0 || out[*count - 1] != value) out[(*count)++] = value;
}

static int sgp_acc_text_collect_boundaries(const char *text, int length,
    int boundary, int *out) {
  int count = sgp_acc_utf8_count(text, length);
  int n = 0;
  if (boundary == 0) {
    for (int i = 0; i <= count; i++) out[n++] = i;
    return n;
  }
  if (boundary == 1 || boundary == 2) {
    sgp_acc_boundary_add(out, &n, 0);
    for (int i = 0; i < count; i++) {
      uint32_t current = sgp_acc_utf8_char_at(text, length, i);
      int is_word = sgp_acc_cp_is_word(current);
      if (!is_word) continue;
      int prev_word = i > 0 && sgp_acc_cp_is_word(
        sgp_acc_utf8_char_at(text, length, i - 1));
      int next_word = i + 1 < count && sgp_acc_cp_is_word(
        sgp_acc_utf8_char_at(text, length, i + 1));
      if (boundary == 1 && !prev_word)
        sgp_acc_boundary_add(out, &n, i);
      if (boundary == 2 && !next_word)
        sgp_acc_boundary_add(out, &n, i + 1);
    }
    sgp_acc_boundary_add(out, &n, count);
    return n;
  }
  if (boundary == 3 || boundary == 4) {
    sgp_acc_boundary_add(out, &n, 0);
    int i = 0;
    while (i < count) {
      while (i < count) {
        uint32_t c = sgp_acc_utf8_char_at(text, length, i);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') i++;
        else break;
      }
      if (i >= count) break;
      int start = i;
      int end = i;
      while (end < count) {
        uint32_t c = sgp_acc_utf8_char_at(text, length, end);
        if (c == '.' || c == '!' || c == '?') { end++; break; }
        if (c == '\r' || c == '\n') break;
        end++;
      }
      if (boundary == 3) sgp_acc_boundary_add(out, &n, start);
      else sgp_acc_boundary_add(out, &n, end);
      i = end > start ? end : start + 1;
    }
    sgp_acc_boundary_add(out, &n, count);
    return n;
  }
  sgp_acc_boundary_add(out, &n, 0);
  int byte = 0;
  int cp = 0;
  while (byte < length) {
    unsigned char c = (unsigned char)text[byte];
    if (c == '\r' || c == '\n') {
      if (boundary == 6) sgp_acc_boundary_add(out, &n, cp);
      if (c == '\r' && byte + 1 < length && text[byte + 1] == '\n') {
        byte++;
        cp++;
      }
      byte++;
      cp++;
      if (boundary == 5) sgp_acc_boundary_add(out, &n, cp);
      continue;
    }
    int consumed = 0;
    sgp_acc_utf8_decode((const unsigned char *)text + byte, length - byte,
      &consumed);
    if (consumed < 1) consumed = 1;
    byte += consumed;
    cp++;
  }
  sgp_acc_boundary_add(out, &n, count);
  return n;
}

static void sgp_acc_text_boundary_range(const char *text, int length,
    int offset, int boundary, int mode, int *out_start, int *out_end) {
  int count = sgp_acc_utf8_count(text, length);
  if (offset < 0) offset = 0;
  if (offset > count) offset = count;
  *out_start = offset;
  *out_end = offset;
  if (boundary < 0 || boundary > 6) return;
  int *bounds = g_new(int, (gsize)count + 2);
  int n = sgp_acc_text_collect_boundaries(text, length, boundary, bounds);
  int found = 0;
  if (mode == 0) {
    for (int i = 0; i + 1 < n; i++) {
      if (bounds[i] <= offset && offset < bounds[i + 1]) {
        *out_start = bounds[i];
        *out_end = bounds[i + 1];
        found = 1;
        break;
      }
    }
    if (!found) { *out_start = offset; *out_end = offset; }
  } else if (mode == 1) {
    for (int i = 0; i + 1 < n; i++) {
      if (bounds[i + 1] <= offset) {
        *out_start = bounds[i];
        *out_end = bounds[i + 1];
        found = 1;
      } else {
        break;
      }
    }
    if (!found) { *out_start = 0; *out_end = 0; }
  } else {
    for (int i = 0; i + 1 < n; i++) {
      if (bounds[i] >= offset) {
        *out_start = bounds[i];
        *out_end = bounds[i + 1];
        found = 1;
        break;
      }
    }
    if (!found) { *out_start = count; *out_end = count; }
  }
  g_free(bounds);
}

static void sgp_acc_return_text_range(GDBusMethodInvocation *invocation,
    const char *text, int length, int start_char, int end_char) {
  int count = sgp_acc_utf8_count(text, length);
  if (start_char < 0) start_char = 0;
  if (end_char < 0 || end_char > count) end_char = count;
  if (start_char > count) start_char = count;
  if (end_char < start_char) end_char = start_char;
  int start_byte = sgp_acc_utf8_byte_offset(text, length, start_char);
  int end_byte = sgp_acc_utf8_byte_offset(text, length, end_char);
  char *slice = g_strndup(text + start_byte, (gsize)(end_byte - start_byte));
  GVariant *args[3];
  args[0] = g_variant_new_string(slice);
  args[1] = g_variant_new_int32(start_char);
  args[2] = g_variant_new_int32(end_char);
  g_free(slice);
  g_dbus_method_invocation_return_value(invocation,
    g_variant_new_tuple(args, 3));
}

static GVariant *sgp_acc_empty_ss_dict(void) {
  GVariantBuilder builder;
  g_variant_builder_init(&builder, G_VARIANT_TYPE("a{ss}"));
  return g_variant_builder_end(&builder);
}

static int sgp_acc_replace_text_events(int index, const char *new_text,
                                       int new_length) {
  if (index < 0 || index >= SGP_ACC_MAX_NODES || new_text == 0 ||
      new_length < 0 || new_length >= SGP_ACC_TEXT_MAX) return 0;
  char final_text[SGP_ACC_TEXT_MAX];
  int64_t xid = 0;
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = &g_acc_nodes[index];
  if (!node->active || strcmp(node->role, "textbox") != 0 ||
      (node->state_flags & 8) == 0) {
    pthread_mutex_unlock(&g_acc_lock);
    return 0;
  }
  xid = node->xid;
  pthread_mutex_unlock(&g_acc_lock);
  int new_chars = sgp_acc_utf8_count(new_text, new_length);
  memcpy(final_text, new_text, (size_t)new_length);
  final_text[new_length] = 0;
  if (!sgp_acc_queue_text_event(xid, final_text, new_length, new_chars)) {
    return 0;
  }
  pthread_mutex_lock(&g_acc_lock);
  node = &g_acc_nodes[index];
  if (node->active) {
    memcpy(node->text, final_text, (size_t)new_length + 1);
    node->text_length = new_length;
    node->caret = new_chars;
    node->selection_count = 0;
  }
  pthread_mutex_unlock(&g_acc_lock);
  sgp_acc_emit_event(index, "TextChanged", "replace", 0, new_chars,
    final_text);
  sgp_acc_emit_event(index, "TextSelectionChanged", "", 0, 0, "");
  return 1;
}

static void sgp_acc_state_masks_locked(SGPAccNode *node, int is_root,
                                       guint32 masks[2]) {
  masks[0] = 0;
  masks[1] = 0;
  guint32 listed[16];
  int count = sgp_acc_build_states_locked(node, listed, 16, is_root);
  for (int i = 0; i < count; i++) {
    guint32 state = listed[i];
    if (state < 32) masks[0] |= (guint32)1u << state;
    else if (state < 64) masks[1] |= (guint32)1u << (state - 32);
  }
}

static int sgp_acc_parse_text_int(const char *text, int *out) {
  if (text == 0 || text[0] == 0) return 0;
  char *end = 0;
  long value = strtol(text, &end, 10);
  if (end == text || *end != 0 || value < -2147483647L ||
      value > 2147483647L) return 0;
  *out = (int)value;
  return 1;
}

static SGPAccTextStyle *sgp_acc_style_at_locked(SGPAccNode *node,
    int offset, int char_count, int *run_start, int *run_end) {
  if (run_start != 0) *run_start = 0;
  if (run_end != 0) *run_end = char_count;
  if (node == 0) return 0;
  for (int i = 0; i < node->style_count; i++) {
    SGPAccTextStyle *style = &node->styles[i];
    if (offset >= style->start && offset < style->end) {
      if (run_start != 0) *run_start = style->start;
      if (run_end != 0) *run_end = style->end;
      return style;
    }
  }
  int start = 0;
  int end = char_count;
  for (int i = 0; i < node->style_count; i++) {
    SGPAccTextStyle *style = &node->styles[i];
    if (style->end <= offset && style->end > start) start = style->end;
    if (style->start > offset && style->start < end) end = style->start;
  }
  if (run_start != 0) *run_start = start;
  if (run_end != 0) *run_end = end;
  return 0;
}

static int sgp_acc_style_token_rank(const char *token, size_t length) {
  if ((length == 6 && strncmp(token, "italic", 6) == 0) ||
      (length == 7 && strncmp(token, "oblique", 7) == 0)) return 1;
  if (length == 9 && strncmp(token, "underline", 9) == 0) return 2;
  if (length == 13 && strncmp(token, "strikethrough", 13) == 0) return 3;
  if ((length == 11 && strncmp(token, "superscript", 11) == 0) ||
      (length == 9 && strncmp(token, "subscript", 9) == 0)) return 4;
  return 0;
}

static int sgp_acc_style_tokens_valid(const char *style) {
  if (style == 0) return 0;
  if (strcmp(style, "normal") == 0) return 1;
  int last = 0;
  int count = 0;
  const char *cursor = style;
  while (*cursor != 0) {
    const char *start = cursor;
    while (*cursor != 0 && *cursor != '-') cursor++;
    size_t length = (size_t)(cursor - start);
    if (length == 0) return 0;
    int rank = sgp_acc_style_token_rank(start, length);
    if (rank == 0 || rank <= last) return 0;
    last = rank;
    count++;
    if (*cursor == '-') {
      cursor++;
      if (*cursor == 0) return 0;
    }
  }
  return count > 0;
}

static int sgp_acc_style_has(const SGPAccTextStyle *style,
    const char *token) {
  return style != 0 && strstr(style->style, token) != 0;
}

static const char *sgp_acc_text_position(const SGPAccTextStyle *style) {
  if (sgp_acc_style_has(style, "superscript")) return "super";
  if (sgp_acc_style_has(style, "subscript")) return "sub";
  return "normal";
}

static void sgp_acc_text_color(const SGPAccTextStyle *style, char *out,
    size_t capacity) {
  int color = style != 0 && style->color >= 0 ? style->color : 0;
  snprintf(out, capacity, "#%02x%02x%02x", (color >> 16) & 0xFF,
    (color >> 8) & 0xFF, color & 0xFF);
}

static void sgp_acc_text_background(const SGPAccTextStyle *style, char *out,
    size_t capacity) {
  int background = style != 0 && style->background >= 0 ?
    style->background : 16777215;
  snprintf(out, capacity, "#%02x%02x%02x", (background >> 16) & 0xFF,
    (background >> 8) & 0xFF, background & 0xFF);
}

int sgp_acc_node_styles(int64_t xid, const char *packed, int64_t length) {
  if (packed == 0 || length < 0 || length >= 16384) return -1;
  char copy[16384];
  if (length > 0) memcpy(copy, packed, (size_t)length);
  copy[length] = 0;
  SGPAccTextStyle parsed[SGP_ACC_MAX_TEXT_STYLES];
  memset(parsed, 0, sizeof(parsed));
  int count = 0;
  if (length > 0) {
    char *line_save = 0;
    for (char *line = strtok_r(copy, "\n", &line_save); line != 0;
         line = strtok_r(0, "\n", &line_save)) {
      if (count >= SGP_ACC_MAX_TEXT_STYLES) return -1;
      char *field_save = 0;
      char *f_start = strtok_r(line, "\t", &field_save);
      char *f_end = strtok_r(0, "\t", &field_save);
      char *f_family = strtok_r(0, "\t", &field_save);
      char *f_size = strtok_r(0, "\t", &field_save);
      char *f_weight = strtok_r(0, "\t", &field_save);
      char *f_style = strtok_r(0, "\t", &field_save);
      char *f_color = strtok_r(0, "\t", &field_save);
      char *f_background = strtok_r(0, "\t", &field_save);
      if (f_start == 0 || f_end == 0 || f_family == 0 || f_size == 0 ||
          f_weight == 0 || f_style == 0 || f_color == 0 ||
          f_background == 0 || strtok_r(0, "\t", &field_save) != 0) return -1;
      int start = 0, end = 0, size = 0, weight = 0, color = -1, background = -1;
      if (!sgp_acc_parse_text_int(f_start, &start) ||
          !sgp_acc_parse_text_int(f_end, &end) ||
          !sgp_acc_parse_text_int(f_size, &size) ||
          !sgp_acc_parse_text_int(f_weight, &weight) ||
          !sgp_acc_parse_text_int(f_color, &color) ||
          !sgp_acc_parse_text_int(f_background, &background)) return -1;
      if (start < 0 || end <= start || size < 1 || size > 256 ||
          weight < 1 || weight > 1000 || color < -1 || color > 16777215 ||
          background < -1 || background > 16777215 || f_family[0] == 0 ||
          strlen(f_family) >= SGP_ACC_STYLE_FAMILY_MAX) return -1;
      if (!sgp_acc_style_tokens_valid(f_style)) return -1;
      if (count > 0 && start < parsed[count - 1].end) return -1;
      parsed[count].start = start;
      parsed[count].end = end;
      snprintf(parsed[count].family, sizeof(parsed[count].family), "%s",
        f_family);
      parsed[count].size = size;
      parsed[count].weight = weight;
      snprintf(parsed[count].style, sizeof(parsed[count].style), "%s",
        f_style);
      parsed[count].color = color;
      parsed[count].background = background;
      count++;
    }
  }
  int index = -1;
  int changed = 0;
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = sgp_acc_node_for_xid_locked(xid);
  if (node != 0) {
    int chars = sgp_acc_utf8_count(node->text, node->text_length);
    for (int i = 0; i < count; i++) {
      if (parsed[i].end > chars) {
        pthread_mutex_unlock(&g_acc_lock);
        return -1;
      }
    }
    if (node->style_count != count ||
        memcmp(node->styles, parsed, sizeof(parsed)) != 0) changed = 1;
    if (changed) {
      memcpy(node->styles, parsed, sizeof(parsed));
      node->style_count = count;
      index = (int)(node - g_acc_nodes);
    }
  }
  pthread_mutex_unlock(&g_acc_lock);
  if (node == 0) return -1;
  if (changed && index >= 0) {
    sgp_acc_emit_event(index, "TextAttributesChanged", "", 0, 0, "");
  }
  return 0;
}

static GVariant *sgp_acc_text_attributes_at_locked(SGPAccNode *node,
    int offset, int *run_start, int *run_end) {
  int char_count = node != 0 ?
    sgp_acc_utf8_count(node->text, node->text_length) : 0;
  if (offset < 0) offset = 0;
  if (offset > char_count) offset = char_count;
  SGPAccTextStyle *style = sgp_acc_style_at_locked(node, offset, char_count,
    run_start, run_end);
  char size_text[32];
  char weight_text[32];
  if (style != 0) {
    snprintf(size_text, sizeof(size_text), "%d", style->size);
    snprintf(weight_text, sizeof(weight_text), "%d", style->weight);
  } else {
    snprintf(size_text, sizeof(size_text), "12");
    snprintf(weight_text, sizeof(weight_text), "400");
  }
  GVariantBuilder builder;
  g_variant_builder_init(&builder, G_VARIANT_TYPE("a{ss}"));
  g_variant_builder_add(&builder, "{ss}", "family",
    style != 0 ? style->family : "DejaVu Sans");
  g_variant_builder_add(&builder, "{ss}", "size", size_text);
  g_variant_builder_add(&builder, "{ss}", "weight", weight_text);
  g_variant_builder_add(&builder, "{ss}", "style",
    style != 0 ? style->style : "normal");
  g_variant_builder_add(&builder, "{ss}", "underline",
    sgp_acc_style_has(style, "underline") ? "single" : "none");
  g_variant_builder_add(&builder, "{ss}", "strikethrough",
    sgp_acc_style_has(style, "strikethrough") ? "true" : "false");
  g_variant_builder_add(&builder, "{ss}", "text-position",
    sgp_acc_text_position(style));
  char color_text[16];
  sgp_acc_text_color(style, color_text, sizeof(color_text));
  g_variant_builder_add(&builder, "{ss}", "fg-color", color_text);
  sgp_acc_text_background(style, color_text, sizeof(color_text));
  g_variant_builder_add(&builder, "{ss}", "bg-color", color_text);
  g_variant_builder_add(&builder, "{ss}", "direction", "ltr");
  g_variant_builder_add(&builder, "{ss}", "wrap-mode", "word");
  g_variant_builder_add(&builder, "{ss}", "justification", "left");
  if (node != 0) {
    g_variant_builder_add(&builder, "{ss}", "editable",
      (node->state_flags & 8) != 0 ? "true" : "false");
    g_variant_builder_add(&builder, "{ss}", "readonly",
      (node->state_flags & 16) != 0 ? "true" : "false");
    g_variant_builder_add(&builder, "{ss}", "language",
      node->language[0] != 0 ? node->language : "C");
  } else {
    g_variant_builder_add(&builder, "{ss}", "editable", "false");
    g_variant_builder_add(&builder, "{ss}", "readonly", "true");
    g_variant_builder_add(&builder, "{ss}", "language", "C");
  }
  return g_variant_builder_end(&builder);
}

static GVariant *sgp_acc_text_attributes_locked(SGPAccNode *node) {
  GVariantBuilder builder;
  g_variant_builder_init(&builder, G_VARIANT_TYPE("a{ss}"));
  g_variant_builder_add(&builder, "{ss}", "family", "DejaVu Sans");
  g_variant_builder_add(&builder, "{ss}", "size", "12");
  g_variant_builder_add(&builder, "{ss}", "weight", "400");
  g_variant_builder_add(&builder, "{ss}", "style", "normal");
  g_variant_builder_add(&builder, "{ss}", "underline", "none");
  g_variant_builder_add(&builder, "{ss}", "strikethrough", "false");
  g_variant_builder_add(&builder, "{ss}", "text-position", "normal");
  g_variant_builder_add(&builder, "{ss}", "fg-color", "#000000");
  g_variant_builder_add(&builder, "{ss}", "bg-color", "#ffffff");
  g_variant_builder_add(&builder, "{ss}", "direction", "ltr");
  g_variant_builder_add(&builder, "{ss}", "wrap-mode", "word");
  g_variant_builder_add(&builder, "{ss}", "justification", "left");
  if (node != 0) {
    g_variant_builder_add(&builder, "{ss}", "editable",
      (node->state_flags & 8) != 0 ? "true" : "false");
    g_variant_builder_add(&builder, "{ss}", "readonly",
      (node->state_flags & 16) != 0 ? "true" : "false");
    g_variant_builder_add(&builder, "{ss}", "language",
      node->language[0] != 0 ? node->language : "C");
  } else {
    g_variant_builder_add(&builder, "{ss}", "editable", "false");
    g_variant_builder_add(&builder, "{ss}", "readonly", "true");
    g_variant_builder_add(&builder, "{ss}", "language", "C");
  }
  return g_variant_builder_end(&builder);
}

static void sgp_acc_text_attribute_locked(SGPAccNode *node, int offset,
    const char *name, char *out, size_t capacity) {
  if (out == 0 || capacity == 0) return;
  out[0] = 0;
  if (name == 0) return;
  int char_count = node != 0 ?
    sgp_acc_utf8_count(node->text, node->text_length) : 0;
  if (offset < 0) offset = 0;
  if (offset > char_count) offset = char_count;
  SGPAccTextStyle *style = sgp_acc_style_at_locked(node, offset, char_count,
    0, 0);
  const char *value = "";
  if (strcmp(name, "family") == 0)
    value = style != 0 ? style->family : "DejaVu Sans";
  else if (strcmp(name, "size") == 0) {
    if (style != 0) {
      snprintf(out, capacity, "%d", style->size);
      return;
    }
    value = "12";
  } else if (strcmp(name, "weight") == 0) {
    if (style != 0) {
      snprintf(out, capacity, "%d", style->weight);
      return;
    }
    value = "400";
  } else if (strcmp(name, "style") == 0)
    value = style != 0 ? style->style : "normal";
  else if (strcmp(name, "underline") == 0)
    value = sgp_acc_style_has(style, "underline") ? "single" : "none";
  else if (strcmp(name, "strikethrough") == 0)
    value = sgp_acc_style_has(style, "strikethrough") ? "true" : "false";
  else if (strcmp(name, "text-position") == 0)
    value = sgp_acc_text_position(style);
  else if (strcmp(name, "fg-color") == 0) {
    sgp_acc_text_color(style, out, capacity);
    return;
  }
  else if (strcmp(name, "bg-color") == 0) {
    sgp_acc_text_background(style, out, capacity);
    return;
  }
  else if (strcmp(name, "direction") == 0) value = "ltr";
  else if (strcmp(name, "wrap-mode") == 0) value = "word";
  else if (strcmp(name, "justification") == 0) value = "left";
  else if (strcmp(name, "editable") == 0)
    value = node != 0 && (node->state_flags & 8) != 0 ? "true" : "false";
  else if (strcmp(name, "readonly") == 0)
    value = node != 0 && (node->state_flags & 16) != 0 ? "true" : "false";
  else if (strcmp(name, "language") == 0)
    value = node != 0 && node->language[0] != 0 ? node->language : "C";
  sgp_acc_copy_text(out, capacity, value, strlen(value));
}

static GVariant *sgp_acc_interfaces_locked(SGPAccNode *node, int is_root) {
  GVariantBuilder builder;
  g_variant_builder_init(&builder, G_VARIANT_TYPE("as"));
  g_variant_builder_add(&builder, "s", "org.a11y.atspi.Accessible");
  if (is_root) {
    g_variant_builder_add(&builder, "s", "org.a11y.atspi.Application");
    g_variant_builder_add(&builder, "s", "org.a11y.atspi.Socket");
  } else {
    g_variant_builder_add(&builder, "s", "org.a11y.atspi.Action");
    g_variant_builder_add(&builder, "s", "org.a11y.atspi.Component");
    if (sgp_acc_is_text_role(node)) {
      g_variant_builder_add(&builder, "s", "org.a11y.atspi.Text");
      if (sgp_acc_is_editable_node(node)) {
        g_variant_builder_add(&builder, "s", "org.a11y.atspi.EditableText");
      }
    }
    if (node != 0 && (strcmp(node->role, "list") == 0 ||
        strcmp(node->role, "tablist") == 0)) {
      g_variant_builder_add(&builder, "s", "org.a11y.atspi.Selection");
    }
  }
  return g_variant_builder_end(&builder);
}

static void sgp_acc_cache_append_item(GVariantBuilder *items,
    SGPAccObject *object, SGPAccNode *node) {
  char path[256];
  char node_path[256];
  char parent_path[256];
  int is_root = object == 0 || object->index < 0;
  sgp_acc_path(path, sizeof(path), object);
  snprintf(node_path, sizeof(node_path), "%s", path);
  const char *bus = g_acc_bus_name ? g_acc_bus_name : "";
  const char *parent_bus = bus;
  if (is_root) {
    snprintf(parent_path, sizeof(parent_path), "/org/a11y/atspi/null");
    parent_bus = "";
  } else {
    int parent_slot = sgp_acc_parent_slot_locked(node);
    if (parent_slot < 0) {
      snprintf(parent_path, sizeof(parent_path),
        "/org/a11y/atspi/accessible/root");
    } else {
      SGPAccObject parent_object = { parent_slot };
      sgp_acc_path(parent_path, sizeof(parent_path), &parent_object);
    }
  }
  int index_in_parent = -1;
  if (!is_root && node != 0) {
    int parent_slot = sgp_acc_parent_slot_locked(node);
    SGPAccNode *parent = parent_slot >= 0 ? &g_acc_nodes[parent_slot] : 0;
    int64_t parent_xid = parent == 0 ? 0 : parent->xid;
    int cursor = 0;
    for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
      SGPAccNode *candidate = &g_acc_nodes[i];
      if (!candidate->active || (candidate->state_flags & 4) == 0) continue;
      int match = parent == 0 ? candidate->is_top :
        (!candidate->is_top && candidate->parent_xid == parent_xid);
      if (!match) continue;
      if (candidate == node) { index_in_parent = cursor; break; }
      cursor++;
    }
  }
  int child_count = sgp_acc_child_count_locked(node);
  GVariant *interfaces = sgp_acc_interfaces_locked(node, is_root);
  guint32 masks[2];
  sgp_acc_state_masks_locked(node, is_root, masks);
  GVariant *states = g_variant_new_fixed_array(G_VARIANT_TYPE_UINT32, masks,
    2, sizeof(guint32));
  const char *name = is_root ? "Sprout" : (node != 0 ? node->name : "");
  const char *desc = is_root ? "" : (node != 0 ? node->description : "");
  guint32 role = is_root ? 75 : sgp_acc_role_number(node);
  GVariantBuilder item;
  g_variant_builder_init(&item,
    G_VARIANT_TYPE("((so)(so)(so)iiassusau)"));
  g_variant_builder_add_value(&item, g_variant_new("(so)", bus, node_path));
  g_variant_builder_add_value(&item,
    g_variant_new("(so)", bus, "/org/a11y/atspi/accessible/root"));
  g_variant_builder_add_value(&item,
    g_variant_new("(so)", parent_bus, parent_path));
  g_variant_builder_add(&item, "i", index_in_parent);
  g_variant_builder_add(&item, "i", child_count);
  g_variant_builder_add_value(&item, interfaces);
  g_variant_builder_add(&item, "s", name);
  g_variant_builder_add(&item, "u", role);
  g_variant_builder_add(&item, "s", desc);
  g_variant_builder_add_value(&item, states);
  g_variant_builder_add_value(items, g_variant_builder_end(&item));
}

static SGPAccNode *sgp_acc_child_at_locked(SGPAccNode *parent,
    int wanted) {
  if (parent == 0 || wanted < 0) return 0;
  int64_t parent_xid = parent->xid;
  int cursor = 0;
  for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
    SGPAccNode *node = &g_acc_nodes[i];
    if (!node->active || node->is_top || node->parent_xid != parent_xid ||
        (node->state_flags & 4) == 0) continue;
    if (cursor == wanted) return node;
    cursor++;
  }
  return 0;
}

static int sgp_acc_selected_child_count_locked(SGPAccNode *parent) {
  if (parent == 0) return 0;
  int64_t parent_xid = parent->xid;
  int count = 0;
  for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
    SGPAccNode *node = &g_acc_nodes[i];
    if (!node->active || node->is_top || node->parent_xid != parent_xid ||
        (node->state_flags & 4) == 0) continue;
    if ((node->state_flags & 128) != 0) count++;
  }
  return count;
}

static void sgp_acc_method_call(GDBusConnection *connection,
    const gchar *sender, const gchar *object_path,
    const gchar *interface_name, const gchar *method_name,
    GVariant *parameters, GDBusMethodInvocation *invocation,
    gpointer user_data) {
  (void)connection; (void)sender; (void)object_path;
  SGPAccObject *object = (SGPAccObject *)user_data;
  SGPAccNode *node = sgp_acc_node_for_object(object);
  int is_root = object == 0 || object->index < 0;

  if (strcmp(interface_name, "org.a11y.atspi.Application") == 0) {
    if (strcmp(method_name, "GetLocale") == 0) {
      sgp_acc_return_one(invocation, g_variant_new_string("C"));
      return;
    }
    if (strcmp(method_name, "GetApplicationBusAddress") == 0) {
      sgp_acc_return_one(invocation, g_variant_new_string(""));
      return;
    }
  }
  if (strcmp(interface_name, "org.a11y.atspi.Socket") == 0) {
    if (strcmp(method_name, "Embed") == 0) {
      const char *app_name = 0;
      const char *app_path = 0;
      g_variant_get(parameters, "((&s&o))", &app_name, &app_path);
      sgp_acc_return_one(invocation,
        g_variant_new("(so)", g_acc_bus_name ? g_acc_bus_name : "",
          "/org/a11y/atspi/accessible/root"));
      return;
    }
    if (strcmp(method_name, "Unembed") == 0 ||
        strcmp(method_name, "Embedded") == 0) {
      g_dbus_method_invocation_return_value(invocation, 0);
      return;
    }
  }

  if (strcmp(interface_name, "org.a11y.atspi.Cache") == 0) {
    if (strcmp(method_name, "GetItems") == 0) {
      GVariantBuilder items;
      g_variant_builder_init(&items,
        G_VARIANT_TYPE("a((so)(so)(so)iiassusau)"));
      pthread_mutex_lock(&g_acc_lock);
      sgp_acc_cache_append_item(&items, &g_acc_root_object, 0);
      for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
        SGPAccNode *candidate = &g_acc_nodes[i];
        if (!candidate->active || (candidate->state_flags & 4) == 0) continue;
        SGPAccObject node_object = { i };
        sgp_acc_cache_append_item(&items, &node_object, candidate);
      }
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation, g_variant_builder_end(&items));
      return;
    }
  }

  if (strcmp(interface_name, "org.a11y.atspi.Text") == 0) {
    char text[SGP_ACC_TEXT_MAX];
    int text_length = 0;
    int caret = 0;
    int selection_count = 0;
    int selection_starts[SGP_ACC_MAX_SELECTIONS];
    int selection_ends[SGP_ACC_MAX_SELECTIONS];
    int x = 0, y = 0, width = 0, height = 0;
    int coord_x[3] = { 0, 0, 0 };
    int coord_y[3] = { 0, 0, 0 };
    int scroll_top = 0;
    int scroll_left = 0;
    int64_t node_xid = 0;
    int index = node != 0 ? (int)(node - g_acc_nodes) : -1;
    pthread_mutex_lock(&g_acc_lock);
    if (node != 0) {
      text_length = node->text_length;
      memcpy(text, node->text, (size_t)text_length);
      text[text_length] = 0;
      caret = node->caret;
      selection_count = node->selection_count;
      for (int si = 0; si < selection_count && si < SGP_ACC_MAX_SELECTIONS;
           si++) {
        selection_starts[si] = node->selection_start[si];
        selection_ends[si] = node->selection_end[si];
      }
      x = node->x; y = node->y; width = node->width; height = node->height;
      scroll_top = node->scroll_top;
      scroll_left = node->scroll_left;
      node_xid = node->xid;
      for (int ci = 0; ci < 3; ci++)
        sgp_acc_node_coords_locked(node, (guint32)ci, &coord_x[ci],
          &coord_y[ci]);
    } else {
      text[0] = 0;
    }
    pthread_mutex_unlock(&g_acc_lock);
    int count = sgp_acc_utf8_count(text, text_length);
    if (strcmp(method_name, "GetText") == 0) {
      gint32 start = 0, end = -1;
      g_variant_get(parameters, "(ii)", &start, &end);
      if (end < 0 || end > count) end = count;
      if (start < 0) start = 0;
      if (start > count) start = count;
      if (end < start) end = start;
      int bs = sgp_acc_utf8_byte_offset(text, text_length, start);
      int be = sgp_acc_utf8_byte_offset(text, text_length, end);
      char *slice = g_strndup(text + bs, (gsize)(be - bs));
      GVariant *value = g_variant_new_string(slice);
      g_free(slice);
      sgp_acc_return_one(invocation, value);
      return;
    }
    if (strcmp(method_name, "GetCharacterAtOffset") == 0) {
      gint32 offset = 0;
      g_variant_get(parameters, "(i)", &offset);
      uint32_t cp = sgp_acc_utf8_char_at(text, text_length, offset);
      sgp_acc_return_one(invocation,
        g_variant_new_int32(cp == 0xFFFFFFFFu ? -1 : (gint32)cp));
      return;
    }
    if (strcmp(method_name, "SetCaretOffset") == 0) {
      gint32 offset = 0;
      g_variant_get(parameters, "(i)", &offset);
      int ok = node != 0 && sgp_acc_is_text_role(node) && offset >= 0 &&
        offset <= count;
      if (ok) {
        pthread_mutex_lock(&g_acc_lock);
        if (node->active) node->caret = offset;
        pthread_mutex_unlock(&g_acc_lock);
        sgp_acc_emit_event(index, "TextCaretMoved", "", offset, 0, "");
      }
      sgp_acc_return_one(invocation, g_variant_new_boolean(ok));
      return;
    }
    if (strcmp(method_name, "GetStringAtOffset") == 0) {
      gint32 offset = 0;
      guint32 granularity = 0;
      g_variant_get(parameters, "(iu)", &offset, &granularity);
      if (offset < 0) offset = 0;
      if (offset > count) offset = count;
      int start = offset, end = offset;
      if (granularity == 0) {
        end = offset < count ? offset + 1 : offset;
      } else if (granularity == 1) {
        sgp_acc_word_bounds_for(text, text_length, offset, &start, &end);
      } else if (granularity == 2) {
        sgp_acc_sentence_bounds_for(text, text_length, offset, &start, &end);
      } else if (granularity == 3) {
        int line = 0, col = 0;
        sgp_acc_text_offset_line_col(text, text_length, offset, &line, &col);
        int line_start = 0, line_len = 0;
        if (sgp_acc_text_line_bounds_for(text, text_length, line, &line_start,
              &line_len)) {
          start = line_start;
          end = line_start + line_len;
        }
      } else {
        sgp_acc_paragraph_bounds_for(text, text_length, offset, &start, &end);
      }
      sgp_acc_return_text_range(invocation, text, text_length, start, end);
      return;
    }
    if (strcmp(method_name, "GetTextAtOffset") == 0 ||
        strcmp(method_name, "GetTextBeforeOffset") == 0 ||
        strcmp(method_name, "GetTextAfterOffset") == 0) {
      gint32 offset = 0;
      guint32 boundary = 0;
      g_variant_get(parameters, "(iu)", &offset, &boundary);
      int mode = strcmp(method_name, "GetTextBeforeOffset") == 0 ? 1 :
        (strcmp(method_name, "GetTextAfterOffset") == 0 ? 2 : 0);
      int start = 0, end = 0;
      sgp_acc_text_boundary_range(text, text_length, offset, (int)boundary,
        mode, &start, &end);
      sgp_acc_return_text_range(invocation, text, text_length, start, end);
      return;
    }
    if (strcmp(method_name, "GetAttributeValue") == 0) {
      gint32 offset = 0;
      const char *attribute_name = 0;
      g_variant_get(parameters, "(i&s)", &offset, &attribute_name);
      char value[256];
      pthread_mutex_lock(&g_acc_lock);
      sgp_acc_text_attribute_locked(node, offset, attribute_name, value,
        sizeof(value));
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation, g_variant_new_string(value));
      return;
    }
    if (strcmp(method_name, "GetAttributes") == 0 ||
        strcmp(method_name, "GetAttributeRun") == 0) {
      gint32 offset = 0;
      if (strcmp(method_name, "GetAttributes") == 0) {
        g_variant_get(parameters, "(i)", &offset);
      } else {
        gboolean include_defaults = FALSE;
        g_variant_get(parameters, "(ib)", &offset, &include_defaults);
        (void)include_defaults;
      }
      if (offset < 0) offset = 0;
      if (offset > count) offset = count;
      int run_start = 0;
      int run_end = count;
      pthread_mutex_lock(&g_acc_lock);
      GVariant *dict = sgp_acc_text_attributes_at_locked(node, offset,
        &run_start, &run_end);
      pthread_mutex_unlock(&g_acc_lock);
      GVariant *args[3] = { dict, g_variant_new_int32(run_start),
        g_variant_new_int32(run_end) };
      g_dbus_method_invocation_return_value(invocation,
        g_variant_new_tuple(args, 3));
      return;
    }
    if (strcmp(method_name, "GetDefaultAttributes") == 0 ||
        strcmp(method_name, "GetDefaultAttributeSet") == 0) {
      pthread_mutex_lock(&g_acc_lock);
      GVariant *dict = sgp_acc_text_attributes_locked(node);
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation, dict);
      return;
    }
    if (strcmp(method_name, "GetCharacterExtents") == 0 ||
        strcmp(method_name, "GetRangeExtents") == 0) {
      gint32 offset = 0;
      gint32 end = 0;
      guint32 coord = 0;
      if (strcmp(method_name, "GetCharacterExtents") == 0)
        g_variant_get(parameters, "(iu)", &offset, &coord);
      else
        g_variant_get(parameters, "(iiu)", &offset, &end, &coord);
      if (coord > 2) coord = 0;
      int start = offset;
      int finish = offset + 1;
      if (strcmp(method_name, "GetRangeExtents") == 0) {
        start = offset < end ? offset : end;
        finish = offset < end ? end : offset;
      }
      if (start < 0) start = 0;
      if (start > count) start = count;
      if (finish < start) finish = start;
      if (finish > count) finish = count;
      int start_line = 0, start_col = 0;
      sgp_acc_text_offset_line_col(text, text_length, start, &start_line,
        &start_col);
      int cy = coord_y[coord] + (start_line - scroll_top) * 16;
      int cx = 0, cw = 8, ch = 16;
      if (strcmp(method_name, "GetCharacterExtents") == 0) {
        cx = coord_x[coord] + (start_col - scroll_left) * 8;
      } else if (finish <= start) {
        cx = coord_x[coord] + (start_col - scroll_left) * 8;
      } else {
        int last_line = 0, last_col = 0;
        sgp_acc_text_offset_line_col(text, text_length, finish - 1,
          &last_line, &last_col);
        if (last_line == start_line) {
          cx = coord_x[coord] + (start_col - scroll_left) * 8;
          cw = (last_col - start_col + 1) * 8;
        } else {
          int max_len = 0;
          int line_count = sgp_acc_text_line_count(text, text_length);
          for (int li = start_line; li <= last_line && li < line_count; li++) {
            int line_start = 0, line_len = 0;
            if (sgp_acc_text_line_bounds_for(text, text_length, li,
                  &line_start, &line_len) && line_len > max_len)
              max_len = line_len;
          }
          cx = coord_x[coord] - scroll_left * 8;
          cw = max_len * 8;
          ch = (last_line - start_line + 1) * 16;
        }
      }
      if (cw <= 0) cw = 8;
      GVariant *args[4] = { g_variant_new_int32(cx),
        g_variant_new_int32(cy), g_variant_new_int32(cw),
        g_variant_new_int32(ch) };
      g_dbus_method_invocation_return_value(invocation,
        g_variant_new_tuple(args, 4));
      return;
    }
    if (strcmp(method_name, "GetOffsetAtPoint") == 0) {
      gint32 px = 0, py = 0;
      guint32 coord = 0;
      g_variant_get(parameters, "(iiu)", &px, &py, &coord);
      if (coord > 2) coord = 0;
      int offset = -1;
      if (node != 0 && width > 0 && height > 0 &&
          px >= coord_x[coord] && py >= coord_y[coord] &&
          px < coord_x[coord] + width && py < coord_y[coord] + height) {
        int line = scroll_top + (py - coord_y[coord]) / 16;
        int line_start = 0, line_len = 0;
        if (sgp_acc_text_line_bounds_for(text, text_length, line,
              &line_start, &line_len)) {
          int col = (px - coord_x[coord]) / 8 + scroll_left;
          if (col < 0) col = 0;
          if (col > line_len) col = line_len;
          offset = line_start + col;
          if (offset < 0) offset = 0;
          if (offset > count) offset = count;
        }
      }
      sgp_acc_return_one(invocation, g_variant_new_int32(offset));
      return;
    }
    if (strcmp(method_name, "GetNSelections") == 0) {
      sgp_acc_return_one(invocation, g_variant_new_int32(selection_count));
      return;
    }
    if (strcmp(method_name, "GetSelection") == 0) {
      gint32 number = 0;
      g_variant_get(parameters, "(i)", &number);
      int start = number >= 0 && number < selection_count ?
        selection_starts[number] : 0;
      int end = number >= 0 && number < selection_count ?
        selection_ends[number] : 0;
      GVariant *args[2] = { g_variant_new_int32(start),
        g_variant_new_int32(end) };
      g_dbus_method_invocation_return_value(invocation,
        g_variant_new_tuple(args, 2));
      return;
    }
    if (strcmp(method_name, "AddSelection") == 0 ||
        strcmp(method_name, "SetSelection") == 0) {
      gint32 number = 0, start = 0, end = 0;
      int is_add = strcmp(method_name, "AddSelection") == 0;
      if (is_add) {
        g_variant_get(parameters, "(ii)", &start, &end);
      } else {
        g_variant_get(parameters, "(iii)", &number, &start, &end);
      }
      int ok = node != 0 && start >= 0 && end >= start && end <= count;
      if (ok) {
        pthread_mutex_lock(&g_acc_lock);
        if (node->active) {
          if (is_add) {
            if (node->selection_count >= SGP_ACC_MAX_SELECTIONS) {
              ok = 0;
            } else {
              for (int si = 0; si < node->selection_count; si++) {
                if (start < node->selection_end[si] &&
                    end > node->selection_start[si]) { ok = 0; break; }
              }
              if (ok) {
                int slot = node->selection_count++;
                node->selection_start[slot] = start;
                node->selection_end[slot] = end;
              }
            }
          } else if (number < 0 || number >= node->selection_count) {
            ok = 0;
          } else {
            for (int si = 0; si < node->selection_count; si++) {
              if (si == number) continue;
              if (start < node->selection_end[si] &&
                  end > node->selection_start[si]) { ok = 0; break; }
            }
            if (ok) {
              node->selection_start[number] = start;
              node->selection_end[number] = end;
            }
          }
        } else {
          ok = 0;
        }
        pthread_mutex_unlock(&g_acc_lock);
        if (ok)
          sgp_acc_emit_event(index, "TextSelectionChanged", "", start, end, "");
      }
      sgp_acc_return_one(invocation, g_variant_new_boolean(ok));
      return;
    }
    if (strcmp(method_name, "RemoveSelection") == 0) {
      gint32 number = 0;
      g_variant_get(parameters, "(i)", &number);
      int ok = node != 0 && number >= 0 && number < selection_count;
      if (ok) {
        pthread_mutex_lock(&g_acc_lock);
        if (node->active && number < node->selection_count) {
          for (int si = number; si + 1 < node->selection_count; si++) {
            node->selection_start[si] = node->selection_start[si + 1];
            node->selection_end[si] = node->selection_end[si + 1];
          }
          node->selection_count--;
        } else {
          ok = 0;
        }
        pthread_mutex_unlock(&g_acc_lock);
        if (ok) sgp_acc_emit_event(index, "TextSelectionChanged", "", 0, 0, "");
      }
      sgp_acc_return_one(invocation, g_variant_new_boolean(ok));
      return;
    }
    if (strcmp(method_name, "GetBoundedRanges") == 0) {
      gint32 px = 0, py = 0, pw = 0, ph = 0;
      guint32 coord = 0, xclip = 0, yclip = 0;
      g_variant_get(parameters, "(iiiiuuu)", &px, &py, &pw, &ph, &coord,
        &xclip, &yclip);
      if (coord > 2) coord = 0;
      if (xclip > 3) xclip = 0;
      if (yclip > 3) yclip = 0;
      GVariantBuilder builder;
      g_variant_builder_init(&builder, G_VARIANT_TYPE("a(iisv)"));
      if (node != 0 && pw > 0 && ph > 0) {
        int run_start = -1;
        for (int i = 0; i <= count; i++) {
          int inside = 0;
          if (i < count) {
            int char_line = 0, char_col = 0;
            sgp_acc_text_offset_line_col(text, text_length, i, &char_line,
              &char_col);
            int left = coord_x[coord] + (char_col - scroll_left) * 8;
            int top = coord_y[coord] + (char_line - scroll_top) * 16;
            inside = sgp_acc_clip_contains(left, left + 8, px, px + pw,
              xclip) && sgp_acc_clip_contains(top, top + 16, py, py + ph,
              yclip);
          }
          if (inside && run_start < 0) run_start = i;
          if (!inside && run_start >= 0) {
            int bs = sgp_acc_utf8_byte_offset(text, text_length, run_start);
            int be = sgp_acc_utf8_byte_offset(text, text_length, i);
            char *content = g_strndup(text + bs, (gsize)(be - bs));
            GVariantBuilder item;
            g_variant_builder_init(&item, G_VARIANT_TYPE("(iisv)"));
            g_variant_builder_add(&item, "i", run_start);
            g_variant_builder_add(&item, "i", i);
            g_variant_builder_add(&item, "s", content);
            g_variant_builder_add_value(&item,
              g_variant_new_variant(g_variant_new_int32(0)));
            g_variant_builder_add_value(&builder,
              g_variant_builder_end(&item));
            g_free(content);
            run_start = -1;
          }
        }
      }
      sgp_acc_return_one(invocation, g_variant_builder_end(&builder));
      return;
    }
    if (strcmp(method_name, "ScrollSubstringTo") == 0 ||
        strcmp(method_name, "ScrollSubstringToPoint") == 0) {
      gint32 start = 0, end = 0;
      gint32 point_x = 0, point_y = 0;
      guint32 kind = 0, coord = 0;
      int is_point = strcmp(method_name, "ScrollSubstringToPoint") == 0;
      if (is_point) {
        g_variant_get(parameters, "(iiuii)", &start, &end, &coord, &point_x,
          &point_y);
      } else {
        g_variant_get(parameters, "(iiu)", &start, &end, &kind);
      }
      int performed = 0;
      if (node != 0 && node_xid != 0 && sgp_acc_is_text_role(node) &&
          count > 0 && start >= 0 && end >= start && end <= count &&
          (is_point ? coord <= 2 : kind <= 6)) {
        int line = 0, col = 0;
        sgp_acc_text_offset_line_col(text, text_length, start, &line, &col);
        if (is_point) {
          int local_x = point_x - coord_x[coord];
          int local_y = point_y - coord_y[coord];
          if (local_x < 0) local_x = 0;
          if (local_y < 0) local_y = 0;
          int desired_left = col - local_x / 8;
          int desired_top = line - local_y / 16;
          if (desired_left < 0) desired_left = 0;
          if (desired_top < 0) desired_top = 0;
          performed = sgp_acc_queue_event(18, node_xid, desired_top,
            desired_left, 0);
        } else {
          performed = sgp_acc_queue_event(15, node_xid, line, col, 0);
        }
      }
      sgp_acc_return_one(invocation,
        g_variant_new_boolean(performed != 0));
      return;
    }
  }

  if (strcmp(interface_name, "org.a11y.atspi.EditableText") == 0) {
    int index = node != 0 ? (int)(node - g_acc_nodes) : -1;
    if (strcmp(method_name, "SetTextContents") == 0) {
      const char *new_text = 0;
      g_variant_get(parameters, "(&s)", &new_text);
      int ok = 0;
      if (new_text != 0) {
        int new_length = (int)strlen(new_text);
        ok = sgp_acc_replace_text_events(index, new_text, new_length);
      }
      sgp_acc_return_one(invocation, g_variant_new_boolean(ok));
      return;
    }
    if (strcmp(method_name, "InsertText") == 0) {
      gint32 position = 0, length = -1;
      const char *insert = 0;
      g_variant_get(parameters, "(i&si)", &position, &insert, &length);
      int ok = 0;
      if (node != 0 && insert != 0) {
        char current[SGP_ACC_TEXT_MAX];
        int current_length = 0;
        pthread_mutex_lock(&g_acc_lock);
        if (node->active) {
          current_length = node->text_length;
          memcpy(current, node->text, (size_t)current_length);
          current[current_length] = 0;
        }
        pthread_mutex_unlock(&g_acc_lock);
        int count = sgp_acc_utf8_count(current, current_length);
        if (position < 0) position = 0;
        if (position > count) position = count;
        int insert_length = (int)strlen(insert);
        if (length > 0 && length < insert_length) insert_length = length;
        int byte_pos = sgp_acc_utf8_byte_offset(current, current_length,
          position);
        if (current_length + insert_length < SGP_ACC_TEXT_MAX) {
          char *combined = g_malloc((gsize)current_length +
            (gsize)insert_length + 1);
          memcpy(combined, current, (size_t)byte_pos);
          memcpy(combined + byte_pos, insert, (size_t)insert_length);
          memcpy(combined + byte_pos + insert_length,
            current + byte_pos, (size_t)(current_length - byte_pos));
          int combined_length = current_length + insert_length;
          combined[combined_length] = 0;
          ok = sgp_acc_replace_text_events(index, combined, combined_length);
          g_free(combined);
        }
      }
      sgp_acc_return_one(invocation, g_variant_new_boolean(ok));
      return;
    }
    if (strcmp(method_name, "DeleteText") == 0) {
      gint32 start = 0, end = 0;
      g_variant_get(parameters, "(ii)", &start, &end);
      int ok = 0;
      if (node != 0) {
        char current[SGP_ACC_TEXT_MAX];
        int current_length = 0;
        pthread_mutex_lock(&g_acc_lock);
        if (node->active) {
          current_length = node->text_length;
          memcpy(current, node->text, (size_t)current_length);
          current[current_length] = 0;
        }
        pthread_mutex_unlock(&g_acc_lock);
        int count = sgp_acc_utf8_count(current, current_length);
        if (start < 0) start = 0;
        if (end > count) end = count;
        if (end >= start && start <= count) {
          int start_byte = sgp_acc_utf8_byte_offset(current, current_length,
            start);
          int end_byte = sgp_acc_utf8_byte_offset(current, current_length, end);
          char *reduced = g_malloc((gsize)current_length + 1);
          memcpy(reduced, current, (size_t)start_byte);
          memcpy(reduced + start_byte, current + end_byte,
            (size_t)(current_length - end_byte));
          int reduced_length = current_length - (end_byte - start_byte);
          reduced[reduced_length] = 0;
          ok = sgp_acc_replace_text_events(index, reduced, reduced_length);
          g_free(reduced);
        }
      }
      sgp_acc_return_one(invocation, g_variant_new_boolean(ok));
      return;
    }
    if (strcmp(method_name, "CopyText") == 0 ||
        strcmp(method_name, "CutText") == 0) {
      gint32 start = 0, end = 0;
      g_variant_get(parameters, "(ii)", &start, &end);
      int ok = 0;
      if (node != 0) {
        char current[SGP_ACC_TEXT_MAX];
        int current_length = 0;
        int editable = 0;
        pthread_mutex_lock(&g_acc_lock);
        if (node->active) {
          editable = sgp_acc_is_editable_node(node);
          current_length = node->text_length;
          memcpy(current, node->text, (size_t)current_length);
          current[current_length] = 0;
        }
        pthread_mutex_unlock(&g_acc_lock);
        int count = sgp_acc_utf8_count(current, current_length);
        if (editable) {
          if (start < 0) start = 0;
          if (end > count) end = count;
          if (end >= start && start <= count) {
            int start_byte = sgp_acc_utf8_byte_offset(current,
              current_length, start);
            int end_byte = sgp_acc_utf8_byte_offset(current, current_length,
              end);
            int selected_length = end_byte - start_byte;
            if (sgp_acc_clipboard_request(1, current + start_byte,
                selected_length, 0, 0, 0)) {
              ok = 1;
              if (strcmp(method_name, "CutText") == 0) {
                char *reduced = g_malloc((gsize)current_length + 1);
                memcpy(reduced, current, (size_t)start_byte);
                memcpy(reduced + start_byte, current + end_byte,
                  (size_t)(current_length - end_byte));
                int reduced_length = current_length - selected_length;
                reduced[reduced_length] = 0;
                ok = sgp_acc_replace_text_events(index, reduced,
                  reduced_length);
                g_free(reduced);
              }
            }
          }
        }
      }
      if (strcmp(method_name, "CopyText") == 0) {
        g_dbus_method_invocation_return_value(invocation, 0);
      } else {
        sgp_acc_return_one(invocation, g_variant_new_boolean(ok));
      }
      return;
    }
    if (strcmp(method_name, "PasteText") == 0) {
      gint32 position = 0;
      g_variant_get(parameters, "(i)", &position);
      int ok = 0;
      if (node != 0) {
        char current[SGP_ACC_TEXT_MAX];
        int current_length = 0;
        int editable = 0;
        pthread_mutex_lock(&g_acc_lock);
        if (node->active) {
          editable = sgp_acc_is_editable_node(node);
          current_length = node->text_length;
          memcpy(current, node->text, (size_t)current_length);
          current[current_length] = 0;
        }
        pthread_mutex_unlock(&g_acc_lock);
        char clip[SGP_ACC_CLIPBOARD_MAX];
        int clip_length = 0;
        if (editable && sgp_acc_clipboard_request(2, "", 0, clip,
            SGP_ACC_CLIPBOARD_MAX - 1, &clip_length) && clip_length >= 0) {
          clip[clip_length] = 0;
          int count = sgp_acc_utf8_count(current, current_length);
          if (position < 0) position = 0;
          if (position > count) position = count;
          int byte_pos = sgp_acc_utf8_byte_offset(current, current_length,
            position);
          if (current_length + clip_length < SGP_ACC_TEXT_MAX) {
            char *combined = g_malloc((gsize)current_length +
              (gsize)clip_length + 1);
            memcpy(combined, current, (size_t)byte_pos);
            memcpy(combined + byte_pos, clip, (size_t)clip_length);
            memcpy(combined + byte_pos + clip_length, current + byte_pos,
              (size_t)(current_length - byte_pos));
            int combined_length = current_length + clip_length;
            combined[combined_length] = 0;
            ok = sgp_acc_replace_text_events(index, combined, combined_length);
            g_free(combined);
          }
        }
      }
      sgp_acc_return_one(invocation, g_variant_new_boolean(ok));
      return;
    }
  }

  if (strcmp(interface_name, "org.a11y.atspi.Action") == 0) {
    int action_count = 0;
    int item_action = 0;
    pthread_mutex_lock(&g_acc_lock);
    action_count = node != 0 && (node->actions & 2) != 0 ? 1 : 0;
    item_action = node != 0 && node->xid < 0 &&
      strcmp(node->role, "list-item") == 0;
    pthread_mutex_unlock(&g_acc_lock);
    const char *action_name = item_action ? "activate" : "click";
    if (strcmp(method_name, "GetName") == 0 ||
        strcmp(method_name, "GetLocalizedName") == 0) {
      gint32 index = 0;
      g_variant_get(parameters, "(i)", &index);
      sgp_acc_return_one(invocation,
        g_variant_new_string(index == 0 && action_count > 0 ?
          action_name : ""));
      return;
    }
    if (strcmp(method_name, "GetDescription") == 0) {
      gint32 index = 0;
      g_variant_get(parameters, "(i)", &index);
      sgp_acc_return_one(invocation,
        g_variant_new_string(index == 0 && action_count > 0 ? "Activate" : ""));
      return;
    }
    if (strcmp(method_name, "GetKeyBinding") == 0) {
      sgp_acc_return_one(invocation, g_variant_new_string(""));
      return;
    }
    if (strcmp(method_name, "GetActions") == 0) {
      GVariantBuilder builder;
      g_variant_builder_init(&builder, G_VARIANT_TYPE("a(sss)"));
      if (action_count > 0)
        g_variant_builder_add(&builder, "(sss)", action_name, "Activate", "");
      GVariant *array = g_variant_builder_end(&builder);
      sgp_acc_return_one(invocation, array);
      return;
    }
    if (strcmp(method_name, "DoAction") == 0) {
      gint32 index = -1;
      g_variant_get(parameters, "(i)", &index);
      int performed = 0;
      if (index == 0 && action_count > 0 && node != 0) {
        if (item_action) {
          int64_t parent_xid = node->parent_xid;
          int item_index = node->item_index;
          performed = sgp_acc_queue_event(14, parent_xid, item_index, 0, 0);
        } else {
          int cx, cy;
          int64_t xid;
          pthread_mutex_lock(&g_acc_lock);
          cx = node->x + node->width / 2;
          cy = node->y + node->height / 2;
          xid = node->xid;
          pthread_mutex_unlock(&g_acc_lock);
          sgp_acc_queue_event(1, xid, cx, cy, 0);
          performed = 1;
        }
      }
      sgp_acc_return_one(invocation, g_variant_new_boolean(performed));
      return;
    }
  }

  if (strcmp(interface_name, "org.a11y.atspi.Component") == 0) {
    if (strcmp(method_name, "GetExtents") == 0) {
      guint32 coordinate_type = 0;
      g_variant_get(parameters, "(u)", &coordinate_type);
      if (coordinate_type > 2) coordinate_type = 0;
      int x = 0, y = 0, w = 0, h = 0;
      pthread_mutex_lock(&g_acc_lock);
      if (node != 0) {
        sgp_acc_node_coords_locked(node, coordinate_type, &x, &y);
        w = node->width; h = node->height;
      }
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation, g_variant_new("(iiii)", x, y, w, h));
      return;
    }
    if (strcmp(method_name, "GetPosition") == 0) {
      guint32 coordinate_type = 0;
      g_variant_get(parameters, "(u)", &coordinate_type);
      if (coordinate_type > 2) coordinate_type = 0;
      int x = 0, y = 0;
      pthread_mutex_lock(&g_acc_lock);
      if (node != 0)
        sgp_acc_node_coords_locked(node, coordinate_type, &x, &y);
      pthread_mutex_unlock(&g_acc_lock);
      GVariant *out[2] = { g_variant_new_int32(x), g_variant_new_int32(y) };
      g_dbus_method_invocation_return_value(invocation,
        g_variant_new_tuple(out, 2));
      return;
    }
    if (strcmp(method_name, "GetSize") == 0) {
      int w = 0, h = 0;
      pthread_mutex_lock(&g_acc_lock);
      if (node != 0) { w = node->width; h = node->height; }
      pthread_mutex_unlock(&g_acc_lock);
      GVariant *out[2] = { g_variant_new_int32(w), g_variant_new_int32(h) };
      g_dbus_method_invocation_return_value(invocation,
        g_variant_new_tuple(out, 2));
      return;
    }
    if (strcmp(method_name, "Contains") == 0) {
      gint32 px = 0, py = 0;
      guint32 coordinate_type = 0;
      g_variant_get(parameters, "(iiu)", &px, &py, &coordinate_type);
      if (coordinate_type > 2) coordinate_type = 0;
      int inside = 0;
      pthread_mutex_lock(&g_acc_lock);
      if (node != 0) {
        int left = 0, top = 0;
        sgp_acc_node_coords_locked(node, coordinate_type, &left, &top);
        inside = px >= left && py >= top &&
          px < left + node->width && py < top + node->height;
      }
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation, g_variant_new_boolean(inside));
      return;
    }
    if (strcmp(method_name, "GetAccessibleAtPoint") == 0) {
      gint32 px = 0, py = 0;
      guint32 coordinate_type = 0;
      g_variant_get(parameters, "(iiu)", &px, &py, &coordinate_type);
      int best = -1;
      long best_area = 0;
      pthread_mutex_lock(&g_acc_lock);
      for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
        SGPAccNode *candidate = &g_acc_nodes[i];
        if (!candidate->active || (candidate->state_flags & 4) == 0 ||
            candidate->width <= 0 || candidate->height <= 0) continue;
        int left = 0, top = 0;
        sgp_acc_node_coords_locked(candidate,
          coordinate_type > 2 ? 0 : coordinate_type, &left, &top);
        if (px < left || py < top || px >= left + candidate->width ||
            py >= top + candidate->height) continue;
        long area = (long)candidate->width * (long)candidate->height;
        if (best < 0 || area <= best_area) {
          best = i;
          best_area = area;
        }
      }
      char path[256];
      snprintf(path, sizeof(path), "/org/a11y/atspi/null");
      if (best >= 0) {
        SGPAccObject object = { best };
        sgp_acc_path(path, sizeof(path), &object);
      }
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation,
        g_variant_new("(so)", best >= 0 && g_acc_bus_name ?
          g_acc_bus_name : "", path));
      return;
    }
    if (strcmp(method_name, "GetLayer") == 0) {
      guint32 layer = node == 0 ? 2 : (node->is_top ? 7 : 3);
      sgp_acc_return_one(invocation, g_variant_new_uint32(layer));
      return;
    }
    if (strcmp(method_name, "GetMDIZOrder") == 0) {
      sgp_acc_return_one(invocation, g_variant_new_int16(-1));
      return;
    }
    if (strcmp(method_name, "GrabFocus") == 0) {
      int performed = 0;
      int64_t target_xid = 0;
      pthread_mutex_lock(&g_acc_lock);
      if (node != 0 && node->xid > 0 && (node->state_flags & 1) != 0 &&
          (node->state_flags & 64) == 0) {
        target_xid = node->xid;
      }
      pthread_mutex_unlock(&g_acc_lock);
      if (target_xid > 0)
        performed = sgp_acc_queue_event(12, target_xid, 0, 0, 0);
      sgp_acc_return_one(invocation, g_variant_new_boolean(performed));
      return;
    }
    if (strcmp(method_name, "GetAlpha") == 0) {
      sgp_acc_return_one(invocation, g_variant_new_double(1.0));
      return;
    }
    if (strcmp(method_name, "SetExtents") == 0 ||
        strcmp(method_name, "SetPosition") == 0 ||
        strcmp(method_name, "SetSize") == 0) {
      gint32 nx = 0, ny = 0, nw = 0, nh = 0;
      guint32 coord = 0;
      int is_extents = strcmp(method_name, "SetExtents") == 0;
      int is_size = strcmp(method_name, "SetSize") == 0;
      if (is_extents)
        g_variant_get(parameters, "(iiiiu)", &nx, &ny, &nw, &nh, &coord);
      else if (is_size)
        g_variant_get(parameters, "(ii)", &nw, &nh);
      else
        g_variant_get(parameters, "(iiu)", &nx, &ny, &coord);
      if (coord > 2) coord = 0;
      int valid = node != 0 && node->active && !node->is_top &&
        node->xid > 0 && (!is_size || (nw > 0 && nh > 0));
      if (is_extents && (nw <= 0 || nh <= 0)) valid = 0;
      int64_t target_xid = 0;
      gint32 parent_x = 0, parent_y = 0;
      if (valid && !is_size) {
        pthread_mutex_lock(&g_acc_lock);
        if (node->active && !node->is_top && node->xid > 0) {
          int frame_x = 0, frame_y = 0, own_x = 0, own_y = 0;
          sgp_acc_node_coords_locked(node, coord, &frame_x, &frame_y);
          sgp_acc_node_coords_locked(node, 2, &own_x, &own_y);
          parent_x = nx - (frame_x - own_x);
          parent_y = ny - (frame_y - own_y);
          target_xid = node->xid;
        } else {
          valid = 0;
        }
        pthread_mutex_unlock(&g_acc_lock);
      } else if (valid && is_size) {
        pthread_mutex_lock(&g_acc_lock);
        if (node->active && !node->is_top && node->xid > 0)
          target_xid = node->xid;
        else
          valid = 0;
        pthread_mutex_unlock(&g_acc_lock);
      }
      int performed = 0;
      if (valid && target_xid != 0) {
        if (is_size) {
          performed = sgp_acc_queue_event(17, target_xid, nw, nh, 0);
        } else {
          performed = sgp_acc_queue_event(16, target_xid, parent_x, parent_y,
            0);
          if (performed && is_extents) {
            if (!sgp_acc_queue_event(17, target_xid, nw, nh, 0))
              performed = 0;
          }
        }
      }
      sgp_acc_return_one(invocation,
        g_variant_new_boolean(performed != 0));
      return;
    }
    if (strcmp(method_name, "ScrollTo") == 0 ||
        strcmp(method_name, "ScrollToPoint") == 0) {
      int is_point = strcmp(method_name, "ScrollToPoint") == 0;
      guint32 scroll_type = 0, coord = 0;
      gint32 point_x = 0, point_y = 0;
      if (is_point)
        g_variant_get(parameters, "(uii)", &coord, &point_x, &point_y);
      else
        g_variant_get(parameters, "(u)", &scroll_type);
      (void)point_x;
      int valid = node != 0 && node->active && (node->state_flags & 4) != 0 &&
        !node->is_top && node->xid > 0;
      if (is_point) {
        if (coord > 2) valid = 0;
      } else if (scroll_type > 6) {
        valid = 0;
      }
      int performed = 0;
      int needs_scroll = 0;
      int64_t target_xid = 0;
      int target_line = 0;
      int target_col = 0;
      if (valid) {
        pthread_mutex_lock(&g_acc_lock);
        if (node->active && (node->state_flags & 4) != 0 &&
            !node->is_top && node->xid > 0) {
          target_xid = node->xid;
          if (strcmp(node->role, "textbox") == 0) {
            int lines = sgp_acc_text_line_count(node->text, node->text_length);
            if (is_point) {
              int frame_x = 0, frame_y = 0;
              sgp_acc_node_coords_locked(node, coord, &frame_x, &frame_y);
              int local_y = point_y - frame_y;
              int local_x = point_x - frame_x;
              if (local_y < 0) local_y = 0;
              if (local_x < 0) local_x = 0;
              target_line = node->scroll_top + local_y / 16;
              if (target_line < 0) target_line = 0;
              if (target_line >= lines) target_line = lines - 1;
              int line_start = 0, line_len = 0;
              if (!sgp_acc_text_line_bounds_for(node->text, node->text_length,
                    target_line, &line_start, &line_len)) line_len = 0;
              target_col = node->scroll_left + local_x / 8;
              if (target_col < 0) target_col = 0;
              if (target_col > line_len) target_col = line_len;
              needs_scroll = 1;
            } else if (scroll_type == 0) {
              target_line = 0;
              target_col = 0;
              needs_scroll = 1;
            } else if (scroll_type == 1) {
              target_line = lines - 1;
              int line_start = 0, line_len = 0;
              if (!sgp_acc_text_line_bounds_for(node->text, node->text_length,
                    target_line, &line_start, &line_len)) line_len = 0;
              target_col = line_len;
              needs_scroll = 1;
            } else if (scroll_type == 2) {
              target_line = 0;
              target_col = -1;
              needs_scroll = 1;
            } else if (scroll_type == 3) {
              target_line = lines - 1;
              target_col = -1;
              needs_scroll = 1;
            } else if (scroll_type == 4) {
              target_line = -1;
              target_col = 0;
              needs_scroll = 1;
            } else if (scroll_type == 5) {
              target_line = -1;
              target_col = 1 << 20;
              needs_scroll = 1;
            } else if (scroll_type == 6) {
              int caret_line = 0, caret_col = 0;
              sgp_acc_text_offset_line_col(node->text, node->text_length,
                node->caret, &caret_line, &caret_col);
              target_line = caret_line;
              if (target_line < 0) target_line = 0;
              if (target_line >= lines) target_line = lines - 1;
              target_col = caret_col;
              needs_scroll = 1;
            }
          } else {
            performed = 1;
          }
        } else {
          valid = 0;
        }
        pthread_mutex_unlock(&g_acc_lock);
      }
      if (valid && needs_scroll && target_xid != 0)
        performed = sgp_acc_queue_event(15, target_xid, target_line,
          target_col, 0);
      sgp_acc_return_one(invocation,
        g_variant_new_boolean(performed != 0));
      return;
    }
  }

  if (strcmp(interface_name, "org.a11y.atspi.Selection") == 0) {
    if (strcmp(method_name, "GetNSelectedChildren") == 0) {
      int count = 0;
      pthread_mutex_lock(&g_acc_lock);
      count = sgp_acc_selected_child_count_locked(node);
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation, g_variant_new_int32(count));
      return;
    }
    if (strcmp(method_name, "GetSelectedChild") == 0) {
      gint32 wanted = 0;
      g_variant_get(parameters, "(i)", &wanted);
      char path[256];
      snprintf(path, sizeof(path), "/org/a11y/atspi/null");
      int slot = -1;
      pthread_mutex_lock(&g_acc_lock);
      if (node != 0 && wanted >= 0) {
        int64_t parent_xid = node->xid;
        int selected_cursor = 0;
        for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
          SGPAccNode *child = &g_acc_nodes[i];
          if (!child->active || child->is_top ||
              child->parent_xid != parent_xid ||
              (child->state_flags & 4) == 0 ||
              (child->state_flags & 128) == 0) continue;
          if (selected_cursor == wanted) { slot = i; break; }
          selected_cursor++;
        }
      }
      if (slot >= 0) {
        SGPAccObject object = { slot };
        sgp_acc_path(path, sizeof(path), &object);
      }
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation,
        g_variant_new("(so)", slot >= 0 && g_acc_bus_name ? g_acc_bus_name : "",
          path));
      return;
    }
    if (strcmp(method_name, "IsChildSelected") == 0) {
      gint32 wanted = 0;
      g_variant_get(parameters, "(i)", &wanted);
      int selected = 0;
      pthread_mutex_lock(&g_acc_lock);
      SGPAccNode *child = sgp_acc_child_at_locked(node, wanted);
      selected = child != 0 && (child->state_flags & 128) != 0;
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation, g_variant_new_boolean(selected));
      return;
    }
    if (strcmp(method_name, "SelectChild") == 0) {
      gint32 child_index = -1;
      g_variant_get(parameters, "(i)", &child_index);
      int64_t parent_xid = 0;
      int item_index = -1;
      pthread_mutex_lock(&g_acc_lock);
      if (node != 0 && (strcmp(node->role, "list") == 0 ||
          strcmp(node->role, "tablist") == 0)) {
        SGPAccNode *child = sgp_acc_child_at_locked(node, child_index);
        if (child != 0 && child->xid < 0 && child->item_index >= 0) {
          parent_xid = node->xid;
          item_index = child->item_index;
        }
      }
      pthread_mutex_unlock(&g_acc_lock);
      int performed = item_index >= 0 ?
        sgp_acc_queue_event(13, parent_xid, 1, item_index, 0) : 0;
      sgp_acc_return_one(invocation, g_variant_new_boolean(performed));
      return;
    }
    if (strcmp(method_name, "ClearSelection") == 0) {
      int64_t parent_xid = 0;
      pthread_mutex_lock(&g_acc_lock);
      if (node != 0 && (strcmp(node->role, "list") == 0 ||
          strcmp(node->role, "tablist") == 0)) parent_xid = node->xid;
      pthread_mutex_unlock(&g_acc_lock);
      int performed = parent_xid != 0 ?
        sgp_acc_queue_event(13, parent_xid, 2, 0, 0) : 0;
      sgp_acc_return_one(invocation, g_variant_new_boolean(performed));
      return;
    }
    if (strcmp(method_name, "SelectAll") == 0) {
      int64_t parent_xid = 0;
      pthread_mutex_lock(&g_acc_lock);
      if (node != 0 && (strcmp(node->role, "list") == 0 ||
          strcmp(node->role, "tablist") == 0)) parent_xid = node->xid;
      pthread_mutex_unlock(&g_acc_lock);
      int performed = parent_xid != 0 ?
        sgp_acc_queue_event(13, parent_xid, 3, 0, 0) : 0;
      sgp_acc_return_one(invocation, g_variant_new_boolean(performed));
      return;
    }
  }

  if (strcmp(interface_name, "org.a11y.atspi.Accessible") == 0) {
    if (strcmp(method_name, "GetRole") == 0) {
      uint32_t role = 0;
      pthread_mutex_lock(&g_acc_lock);
      role = is_root ? 75 : sgp_acc_role_number(node);
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation, g_variant_new_uint32(role));
      return;
    }
    if (strcmp(method_name, "GetRoleName") == 0 ||
        strcmp(method_name, "GetLocalizedRoleName") == 0) {
      const char *role = "application";
      pthread_mutex_lock(&g_acc_lock);
      role = is_root ? "application" : sgp_acc_role_name(node);
      sgp_acc_return_one(invocation, g_variant_new_string(role));
      pthread_mutex_unlock(&g_acc_lock);
      return;
    }
    if (strcmp(method_name, "GetState") == 0) {
      guint32 masks[2] = { 0, 0 };
      pthread_mutex_lock(&g_acc_lock);
      sgp_acc_state_masks_locked(node, is_root, masks);
      pthread_mutex_unlock(&g_acc_lock);
      GVariant *array = g_variant_new_fixed_array(G_VARIANT_TYPE_UINT32,
        masks, 2, sizeof(guint32));
      sgp_acc_return_one(invocation, array);
      return;
    }
    if (strcmp(method_name, "GetAttributes") == 0) {
      GVariantBuilder builder;
      g_variant_builder_init(&builder, G_VARIANT_TYPE("a{ss}"));
      pthread_mutex_lock(&g_acc_lock);
      const char *role = is_root ? "application" : sgp_acc_role_name(node);
      const char *klass = sgp_acc_attribute_class(node);
      char id[64];
      if (is_root || node == 0)
        snprintf(id, sizeof(id), "seed-root");
      else
        snprintf(id, sizeof(id), "seed-%lld", (long long)node->xid);
      g_variant_builder_add(&builder, "{ss}", "toolkit", "Seed");
      g_variant_builder_add(&builder, "{ss}", "toolkit-version", "1.0");
      g_variant_builder_add(&builder, "{ss}", "id", id);
      g_variant_builder_add(&builder, "{ss}", "class", klass);
      g_variant_builder_add(&builder, "{ss}", "role", role);
      if (!is_root && node != 0) {
        if (strcmp(node->role, "textbox") == 0 ||
            strcmp(node->role, "password") == 0) {
          g_variant_builder_add(&builder, "{ss}", "readonly",
            (node->state_flags & 16) != 0 ? "true" : "false");
          g_variant_builder_add(&builder, "{ss}", "editable",
            (node->state_flags & 8) != 0 ? "true" : "false");
        }
        if (strcmp(node->role, "status") == 0)
          g_variant_builder_add(&builder, "{ss}", "live", "polite");
        if (node->language[0] != 0)
          g_variant_builder_add(&builder, "{ss}", "language", node->language);
      }
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation, g_variant_builder_end(&builder));
      return;
    }
    if (strcmp(method_name, "GetRelationSet") == 0) {
      GVariantBuilder builder;
      g_variant_builder_init(&builder, G_VARIANT_TYPE("a(ua(so))"));
      pthread_mutex_lock(&g_acc_lock);
      if (node != 0) {
        for (int i = 0; i < node->relation_count; i++) {
          SGPAccNode *target =
            sgp_acc_node_for_xid_locked(node->relation_targets[i]);
          if (target == 0 || !target->active) continue;
          SGPAccObject object = { (int)(target - g_acc_nodes) };
          char path[256];
          sgp_acc_path(path, sizeof(path), &object);
          GVariantBuilder children;
          g_variant_builder_init(&children, G_VARIANT_TYPE("a(so)"));
          g_variant_builder_add(&children, "(so)",
            g_acc_bus_name ? g_acc_bus_name : "", path);
          GVariant *targets = g_variant_builder_end(&children);
          GVariant *entry = g_variant_new("(u@a(so))",
            (guint32)node->relation_types[i], targets);
          g_variant_builder_add_value(&builder, entry);
        }
      }
      pthread_mutex_unlock(&g_acc_lock);
      GVariant *relations = g_variant_builder_end(&builder);
      sgp_acc_return_one(invocation, relations);
      return;
    }
    if (strcmp(method_name, "GetInterfaces") == 0) {
      GVariant *interfaces = 0;
      pthread_mutex_lock(&g_acc_lock);
      interfaces = sgp_acc_interfaces_locked(node, is_root);
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation, interfaces);
      return;
    }
    if (strcmp(method_name, "GetApplication") == 0) {
      sgp_acc_return_one(invocation,
        g_variant_new("(so)", g_acc_bus_name ? g_acc_bus_name : "",
          "/org/a11y/atspi/accessible/root"));
      return;
    }
    if (strcmp(method_name, "GetChildren") == 0) {
      GVariantBuilder builder;
      pthread_mutex_lock(&g_acc_lock);
      sgp_acc_build_children_locked(is_root ? 0 : node, &builder);
      pthread_mutex_unlock(&g_acc_lock);
      GVariant *children = g_variant_builder_end(&builder);
      sgp_acc_return_one(invocation, children);
      return;
    }
    if (strcmp(method_name, "GetChildAtIndex") == 0) {
      gint32 wanted = 0;
      g_variant_get(parameters, "(i)", &wanted);
      GVariantBuilder builder;
      pthread_mutex_lock(&g_acc_lock);
      sgp_acc_build_children_locked(is_root ? 0 : node, &builder);
      GVariant *children = g_variant_builder_end(&builder);
      gsize count = g_variant_n_children(children);
      char path[256];
      snprintf(path, sizeof(path), "/org/a11y/atspi/null");
      if (wanted >= 0 && (gsize)wanted < count) {
        const char *bus = 0;
        const char *child_path = 0;
        g_variant_get_child(children, (gsize)wanted, "(&s&o)",
          &bus, &child_path);
        sgp_acc_return_one(invocation,
          g_variant_new("(so)", bus, child_path));
      } else {
        sgp_acc_return_one(invocation,
          g_variant_new("(so)", "", path));
      }
      g_variant_unref(children);
      pthread_mutex_unlock(&g_acc_lock);
      return;
    }
    if (strcmp(method_name, "GetIndexInParent") == 0) {
      int index = -1;
      pthread_mutex_lock(&g_acc_lock);
      if (!is_root && node != 0) {
        SGPAccNode *parent = 0;
        int parent_slot = sgp_acc_parent_slot_locked(node);
        if (parent_slot >= 0) parent = &g_acc_nodes[parent_slot];
        int64_t parent_xid = parent == 0 ? 0 : parent->xid;
        int cursor = 0;
        for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
          SGPAccNode *candidate = &g_acc_nodes[i];
          if (!candidate->active || (candidate->state_flags & 4) == 0) continue;
          int match = parent == 0 ? candidate->is_top :
            (!candidate->is_top && candidate->parent_xid == parent_xid);
          if (!match) continue;
          if (candidate == node) { index = cursor; break; }
          cursor++;
        }
      }
      pthread_mutex_unlock(&g_acc_lock);
      sgp_acc_return_one(invocation, g_variant_new_int32(index));
      return;
    }
  }
  g_dbus_method_invocation_return_dbus_error(invocation,
    "org.freedesktop.DBus.Error.UnknownMethod", "unknown accessibility method");
}

static void sgp_acc_register_object(const char *path, SGPAccObject *object,
    const char *const *interfaces, int interface_count) {
  for (int i = 0; i < interface_count; i++) {
    GDBusInterfaceInfo *info =
      g_dbus_node_info_lookup_interface(g_acc_info, interfaces[i]);
    if (info == 0) continue;
    GDBusInterfaceVTable vtable = {
      .method_call = sgp_acc_method_call,
      .get_property = sgp_acc_get_property,
      .set_property = sgp_acc_set_property,
    };
    g_dbus_connection_register_object(g_acc_conn, path, info, &vtable,
      object, 0, 0);
  }
}

static void *sgp_acc_watchdog_thread(void *data) {
  (void)data;
  for (;;) {
    usleep(50000);
    char path[128];
    char buffer[512];
    snprintf(path, sizeof(path), "/proc/self/task/%d/stat",
      (int)g_acc_main_tid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) { syscall(SYS_exit_group, 0); return 0; }
    ssize_t length = read(fd, buffer, sizeof(buffer) - 1);
    close(fd);
    if (length <= 0) continue;
    buffer[length] = 0;
    char *close_paren = strrchr(buffer, ')');
    if (close_paren != 0 && close_paren[1] == ' ' &&
        close_paren[2] == 'Z') {
      syscall(SYS_exit_group, 0);
      return 0;
    }
  }
  return 0;
}

static gpointer sgp_acc_thread(gpointer data) {
  (void)data;
  g_acc_context = g_main_context_new();
  g_main_context_push_thread_default(g_acc_context);
  GError *error = 0;
  GDBusConnection *session = g_bus_get_sync(g_acc_bus_type, 0, &error);
  if (session == 0) {
    if (error) g_error_free(error);
  } else {
    GVariant *reply = g_dbus_connection_call_sync(session, "org.a11y.Bus",
      "/org/a11y/bus", "org.a11y.Bus", "GetAddress", 0,
      G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NONE, 3000, 0, &error);
    if (reply != 0) {
      const char *address = 0;
      g_variant_get(reply, "(&s)", &address);
      if (address != 0 && address[0] != 0) {
        g_acc_conn = g_dbus_connection_new_for_address_sync(address,
          G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
          G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
          0, 0, &error);
      }
      g_variant_unref(reply);
    }
    if (error) { g_error_free(error); error = 0; }
    g_object_unref(session);
  }
  if (g_acc_conn != 0) {
    g_dbus_connection_set_exit_on_close(g_acc_conn, FALSE);
    const char *unique = g_dbus_connection_get_unique_name(g_acc_conn);
    if (unique != 0) g_acc_bus_name = strdup(unique);
    g_acc_info = g_dbus_node_info_new_for_xml(g_acc_xml, &error);
    if (g_acc_info != 0) {
      static const char *root_interfaces[] = {
        "org.a11y.atspi.Accessible", "org.a11y.atspi.Application",
        "org.a11y.atspi.Socket"
      };
      static const char *node_interfaces[] = {
        "org.a11y.atspi.Accessible", "org.a11y.atspi.Action",
        "org.a11y.atspi.Component", "org.a11y.atspi.Text",
        "org.a11y.atspi.EditableText", "org.a11y.atspi.Selection"
      };
      static const char *cache_interfaces[] = { "org.a11y.atspi.Cache" };
      g_acc_root_object.index = -1;
      sgp_acc_register_object("/org/a11y/atspi/accessible/root",
        &g_acc_root_object, root_interfaces, 3);
      sgp_acc_register_object("/org/a11y/atspi/cache",
        &g_acc_root_object, cache_interfaces, 1);
      for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
        char path[256];
        g_acc_node_objects[i].index = i;
        snprintf(path, sizeof(path),
          "/org/a11y/atspi/accessible/seed_%d", i);
        sgp_acc_register_object(path, &g_acc_node_objects[i],
          node_interfaces, 6);
      }
      if (g_acc_bus_name != 0) {
        for (int attempt = 0; attempt < 20; attempt++) {
          GVariant *embedded = g_dbus_connection_call_sync(g_acc_conn,
            "org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root",
            "org.a11y.atspi.Socket", "Embed",
            g_variant_new("((so))", g_acc_bus_name,
              "/org/a11y/atspi/accessible/root"),
            G_VARIANT_TYPE("((so))"), G_DBUS_CALL_FLAGS_NONE, 2000, 0,
            &error);
          if (embedded != 0) {
            g_variant_unref(embedded);
            if (error) { g_error_free(error); error = 0; }
            break;
          }
          if (error) { g_error_free(error); error = 0; }
          g_usleep(100000);
        }
      }
    } else if (error) {
      g_error_free(error);
      error = 0;
    }
  }
  g_acc_loop = g_main_loop_new(g_acc_context, FALSE);
  pthread_mutex_lock(&g_acc_lock);
  g_acc_ready = 1;
  pthread_cond_broadcast(&g_acc_ready_cond);
  pthread_mutex_unlock(&g_acc_lock);
  g_main_loop_run(g_acc_loop);
  g_main_loop_unref(g_acc_loop);
  g_acc_loop = 0;
  if (g_acc_info != 0) {
    g_dbus_node_info_unref(g_acc_info);
    g_acc_info = 0;
  }
  if (g_acc_conn != 0) {
    g_object_unref(g_acc_conn);
    g_acc_conn = 0;
  }
  if (g_acc_bus_name != 0) {
    g_free(g_acc_bus_name);
    g_acc_bus_name = 0;
  }
  g_main_context_pop_thread_default(g_acc_context);
  g_main_context_unref(g_acc_context);
  g_acc_context = 0;
  return 0;
}

void sgp_acc_init(void) {
  if (g_acc_initialized) return;
  g_acc_initialized = 1;
  if (pipe(g_acc_wakeup) != 0) {
    g_acc_wakeup[0] = g_acc_wakeup[1] = -1;
    return;
  }
  fcntl(g_acc_wakeup[0], F_SETFL, O_NONBLOCK);
  fcntl(g_acc_wakeup[1], F_SETFL, O_NONBLOCK);
  g_acc_main_tid = (pid_t)syscall(SYS_gettid);
  pthread_t watchdog;
  if (pthread_create(&watchdog, 0, sgp_acc_watchdog_thread, 0) == 0) {
    pthread_detach(watchdog);
  }
  g_acc_thread = g_thread_new("seed-atspi", sgp_acc_thread, 0);
  pthread_mutex_lock(&g_acc_lock);
  while (!g_acc_ready) pthread_cond_wait(&g_acc_ready_cond, &g_acc_lock);
  pthread_mutex_unlock(&g_acc_lock);
}

void sgp_acc_shutdown(void) {
  if (!g_acc_initialized) return;
  g_acc_initialized = 0;
  pthread_mutex_lock(&g_acc_lock);
  g_acc_ready = 0;
  pthread_mutex_unlock(&g_acc_lock);
  if (g_acc_loop != 0) g_main_loop_quit(g_acc_loop);
  if (g_acc_thread != 0) {
    g_thread_join(g_acc_thread);
    g_acc_thread = 0;
  }
  if (g_acc_wakeup[0] >= 0) close(g_acc_wakeup[0]);
  if (g_acc_wakeup[1] >= 0) close(g_acc_wakeup[1]);
  g_acc_wakeup[0] = g_acc_wakeup[1] = -1;
}

int sgp_acc_node_create(int64_t xid, int64_t parent_xid, int is_top) {
  if (xid == 0) return -1;
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = sgp_acc_node_for_xid_locked(xid);
  if (node == 0) {
    for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
      if (!g_acc_nodes[i].active) { node = &g_acc_nodes[i]; break; }
    }
  }
  if (node == 0) {
    pthread_mutex_unlock(&g_acc_lock);
    return -1;
  }
  memset(node, 0, sizeof(*node));
  node->active = 1;
  node->xid = xid;
  node->parent_xid = parent_xid;
  node->is_top = is_top;
  snprintf(node->role, sizeof(node->role), "%s", is_top ? "window" : "panel");
  node->state_flags = 4;
  pthread_mutex_unlock(&g_acc_lock);
  return 0;
}

void sgp_acc_node_destroy(int64_t xid) {
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = sgp_acc_node_for_xid_locked(xid);
  if (node != 0) node->active = 0;
  if (xid != 0) {
    for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
      SGPAccNode *candidate = &g_acc_nodes[i];
      if (candidate->active && candidate->xid < 0 &&
          candidate->parent_xid == xid) candidate->active = 0;
    }
  }
  pthread_mutex_unlock(&g_acc_lock);
}

void sgp_acc_node_bounds(int64_t xid, int x, int y, int width, int height) {
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = sgp_acc_node_for_xid_locked(xid);
  if (node != 0) {
    node->x = x; node->y = y; node->width = width; node->height = height;
  }
  pthread_mutex_unlock(&g_acc_lock);
}

void sgp_acc_node_visible(int64_t xid, int visible) {
  int index = -1;
  int changed = 0;
  int value = visible != 0;
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = sgp_acc_node_for_xid_locked(xid);
  if (node != 0) {
    int old = (node->state_flags & 4) != 0;
    if (old != value) {
      if (value) node->state_flags |= 4;
      else node->state_flags &= ~4;
      index = (int)(node - g_acc_nodes);
      changed = 1;
    }
  }
  pthread_mutex_unlock(&g_acc_lock);
  if (changed) {
    sgp_acc_emit_state_value(index, "showing", value);
    sgp_acc_emit_state_value(index, "visible", value);
  }
}

void sgp_acc_node_title(int64_t xid, const char *title, int length) {
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = sgp_acc_node_for_xid_locked(xid);
  if (node != 0) sgp_acc_copy_text(node->name, sizeof(node->name), title,
    length < 0 ? 0 : (size_t)length);
  pthread_mutex_unlock(&g_acc_lock);
}

int sgp_acc_node_metadata(int64_t xid, const char *packed, int64_t length) {
  if (packed == 0 || length <= 0) return -1;
  size_t pos = 0, total = (size_t)length;
  char role[64], name[SGP_ACC_NAME_MAX], description[SGP_ACC_DESC_MAX];
  char language[SGP_ACC_LANGUAGE_MAX];
  char *fields[4] = { role, name, description, language };
  size_t caps[4] = { sizeof(role), sizeof(name), sizeof(description),
    sizeof(language) };
  for (int field = 0; field < 4; field++) {
    size_t out = 0;
    while (pos < total && packed[pos] != 0) {
      if (out + 1 < caps[field]) fields[field][out++] = packed[pos];
      pos++;
    }
    fields[field][out] = 0;
    if (pos < total && packed[pos] == 0) pos++;
  }
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = sgp_acc_node_for_xid_locked(xid);
  if (node != 0) {
    sgp_acc_copy_text(node->role, sizeof(node->role), role, strlen(role));
    sgp_acc_copy_text(node->name, sizeof(node->name), name, strlen(name));
    sgp_acc_copy_text(node->description, sizeof(node->description),
      description, strlen(description));
    sgp_acc_copy_text(node->language, sizeof(node->language), language,
      strlen(language));
  }
  pthread_mutex_unlock(&g_acc_lock);
  return node != 0 ? 0 : -1;
}

int sgp_acc_node_items(int64_t xid, const char *packed, int64_t length) {
  if (xid == 0 || length < 0 || length > SGP_ACC_ITEMS_BLOB_MAX ||
      (length > 0 && packed == 0)) return -1;
  char blob[SGP_ACC_ITEMS_BLOB_MAX + 1];
  if (length > 0) memcpy(blob, packed, (size_t)length);
  blob[length] = 0;
  char *item_names[SGP_ACC_MAX_ITEMS];
  int item_lengths[SGP_ACC_MAX_ITEMS];
  int item_count = 0;
  int64_t selected_mask = 0;
  int field_index = 0;
  int pos = 0;
  while (pos < (int)length && field_index <= SGP_ACC_MAX_ITEMS) {
    int start = pos;
    while (pos < (int)length && blob[pos] != 0) pos++;
    int field_end = pos;
    int field_length = field_end - start;
    if (pos < (int)length && blob[pos] == 0) pos++;
    if (field_index == 0) {
      int cursor = start;
      while (cursor < field_end) {
        int sign = 1;
        if (blob[cursor] == '-') { sign = -1; cursor++; }
        int value = 0;
        int digits = 0;
        while (cursor < field_end && blob[cursor] >= '0' &&
               blob[cursor] <= '9') {
          value = value * 10 + (blob[cursor] - '0');
          cursor++;
          digits++;
        }
        if (digits > 0 && sign > 0 && value >= 0 && value < 64)
          selected_mask |= (int64_t)1 << value;
        if (cursor < field_end && blob[cursor] == ',') cursor++;
        else if (cursor < field_end) {
          while (cursor < field_end && blob[cursor] != ',') cursor++;
          if (cursor < field_end) cursor++;
        }
      }
    } else if (item_count < SGP_ACC_MAX_ITEMS) {
      item_names[item_count] = blob + start;
      item_lengths[item_count] = field_length;
      item_count++;
    }
    field_index++;
  }
  int parent_index = -1;
  int old_initialized = 0;
  int64_t old_mask = 0;
  int changed_slots[SGP_ACC_MAX_ITEMS];
  int changed_selected[SGP_ACC_MAX_ITEMS];
  int changed_count = 0;
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *parent = sgp_acc_node_for_xid_locked(xid);
  if (parent == 0) {
    pthread_mutex_unlock(&g_acc_lock);
    return -1;
  }
  parent_index = (int)(parent - g_acc_nodes);
  old_initialized = parent->items_initialized;
  old_mask = parent->item_selected_mask;
  int parent_width = parent->width, parent_height = parent->height;
  int parent_flags = parent->state_flags;
  SGPAccNode *existing[SGP_ACC_MAX_ITEMS];
  memset(existing, 0, sizeof(existing));
  for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
    SGPAccNode *node = &g_acc_nodes[i];
    if (!node->active || node->xid >= 0 || node->parent_xid != xid) continue;
    if (node->item_index >= 0 && node->item_index < item_count &&
        existing[node->item_index] == 0) {
      existing[node->item_index] = node;
    } else {
      node->active = 0;
    }
  }
  for (int index = 0; index < item_count; index++) {
    SGPAccNode *item = existing[index];
    int is_new = item == 0;
    if (is_new) {
      for (int i = 0; i < SGP_ACC_MAX_NODES; i++) {
        if (!g_acc_nodes[i].active) { item = &g_acc_nodes[i]; break; }
      }
      if (item == 0) break;
      memset(item, 0, sizeof(*item));
      item->active = 1;
      item->xid = -(xid * 4096LL + (int64_t)index + 1);
      item->parent_xid = xid;
      item->is_top = 0;
      item->item_index = index;
      snprintf(item->role, sizeof(item->role), "%s", "list-item");
    }
    int old_flags = item->state_flags;
    sgp_acc_copy_text(item->name, sizeof(item->name), item_names[index],
      (size_t)item_lengths[index]);
    item->state_flags = 32 | (parent_flags & 64) |
      (((selected_mask & ((int64_t)1 << index)) != 0) ? 128 : 0) |
      ((parent_flags & 4) != 0 ? 4 : 0);
    item->actions = (parent_flags & 64) != 0 ? 0 : 2;
    item->x = 0;
    item->y = index * 18;
    item->width = parent_width;
    item->height = parent_height > 0 ? 18 : 0;
    if (!is_new && ((old_flags & 128) != (item->state_flags & 128)) &&
        changed_count < SGP_ACC_MAX_ITEMS) {
      changed_slots[changed_count] = (int)(item - g_acc_nodes);
      changed_selected[changed_count] = (item->state_flags & 128) != 0;
      changed_count++;
    }
  }
  parent->items_initialized = 1;
  parent->item_selected_mask = selected_mask;
  parent->item_selected = selected_mask != 0 ? 0 : -1;
  pthread_mutex_unlock(&g_acc_lock);
  for (int i = 0; i < changed_count; i++) {
    sgp_acc_emit_state_value(changed_slots[i], "selected",
      changed_selected[i]);
  }
  if (old_initialized && old_mask != selected_mask) {
    sgp_acc_emit_event(parent_index, "SelectionChanged", "", 0, 0, "");
  }
  return 0;
}

int sgp_acc_node_relations(int64_t xid, const char *packed,
                           int64_t length) {
  if (xid == 0 || length < 0) return -1;
  int types[SGP_ACC_MAX_RELATIONS];
  int64_t targets[SGP_ACC_MAX_RELATIONS];
  int count = 0;
  if (packed != 0 && length > 0) {
    const char *cursor = packed;
    int64_t remaining = length;
    while (remaining > 0 && count < SGP_ACC_MAX_RELATIONS) {
      int type = 0;
      long long target = 0;
      int consumed = 0;
      if (sscanf(cursor, "%d\t%lld%n", &type, &target, &consumed) != 2 ||
          consumed <= 0) break;
      types[count] = type;
      targets[count] = (int64_t)target;
      count++;
      cursor += consumed;
      remaining -= consumed;
      while (remaining > 0 && (*cursor == '\n' || *cursor == '\r')) {
        cursor++;
        remaining--;
      }
    }
  }
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = sgp_acc_node_for_xid_locked(xid);
  if (node != 0) {
    node->relation_count = count;
    for (int i = 0; i < count; i++) {
      node->relation_types[i] = types[i];
      node->relation_targets[i] = targets[i];
    }
  }
  pthread_mutex_unlock(&g_acc_lock);
  return node != 0 ? 0 : -1;
}

int sgp_acc_node_state(int64_t xid, int flags, int actions) {
  int index = -1;
  int old_flags = 0;
  int changed = 0;
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = sgp_acc_node_for_xid_locked(xid);
  if (node != 0) {
    index = (int)(node - g_acc_nodes);
    old_flags = node->state_flags;
    changed = old_flags != flags;
    node->state_flags = flags;
    node->actions = actions;
  }
  pthread_mutex_unlock(&g_acc_lock);
  if (node == 0) return -1;
  if (changed) sgp_acc_emit_state_changes(index, old_flags, flags);
  return 0;
}

int sgp_acc_node_text_scroll(int64_t xid, int top, int left) {
  if (top < 0) top = 0;
  if (left < 0) left = 0;
  int result = -1;
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = sgp_acc_node_for_xid_locked(xid);
  if (node != 0 && node->active) {
    node->scroll_top = top;
    node->scroll_left = left;
    result = 0;
  }
  pthread_mutex_unlock(&g_acc_lock);
  return result;
}

int sgp_acc_node_text(int64_t xid, const char *text, int64_t length,
                      int caret) {
  if (text == 0 || length < 0) return -1;
  if (length >= SGP_ACC_TEXT_MAX) length = SGP_ACC_TEXT_MAX - 1;
  char new_text[SGP_ACC_TEXT_MAX];
  memcpy(new_text, text, (size_t)length);
  new_text[length] = 0;
  char old_text[SGP_ACC_TEXT_MAX];
  int old_length = 0;
  int old_caret = 0;
  int old_selection_count = 0;
  int index = -1;
  int active = 0;
  int text_changed = 0;
  int caret_changed = 0;
  int selection_cleared = 0;
  pthread_mutex_lock(&g_acc_lock);
  SGPAccNode *node = sgp_acc_node_for_xid_locked(xid);
  if (node != 0) {
    index = (int)(node - g_acc_nodes);
    active = node->active;
    old_length = node->text_length;
    memcpy(old_text, node->text, (size_t)old_length);
    old_text[old_length] = 0;
    old_caret = node->caret;
    old_selection_count = node->selection_count;
    text_changed = old_length != (int)length ||
      memcmp(old_text, new_text, (size_t)length) != 0;
    int count = sgp_acc_utf8_count(new_text, (int)length);
    if (caret < 0) caret = 0;
    if (caret > count) caret = count;
    caret_changed = old_caret != caret;
    memcpy(node->text, new_text, (size_t)length + 1);
    node->text_length = (int)length;
    node->caret = caret;
    if (text_changed) {
      selection_cleared = old_selection_count > 0;
      node->selection_count = 0;
    }
  }
  pthread_mutex_unlock(&g_acc_lock);
  if (node == 0 || !active) return -1;
  if (text_changed) {
    int chars = sgp_acc_utf8_count(new_text, (int)length);
    sgp_acc_emit_event(index, "TextChanged", "replace", 0, chars, new_text);
  }
  if (caret_changed) {
    sgp_acc_emit_event(index, "TextCaretMoved", "", caret, 0, "");
  }
  if (selection_cleared) {
    sgp_acc_emit_event(index, "TextSelectionChanged", "", 0, 0, "");
  }
  return 0;
}
