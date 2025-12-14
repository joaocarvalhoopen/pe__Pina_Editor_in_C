// pe - Pina Editor in C
//
// A editor for Linux that maybe can be used by a visually impaired person. (It's in a very experimental stage)
//
// License: MIT Open Source License
//
// pina_editor.c
//
// This uses the Open Source tts - Text To Speech espeak-ng
//
// Linux Arch or Omarchy:
//
//   sudo pacman -S ncurses pkgconf espeak-ng
//
// Build:
//    gcc -std=c11 -Wall -Wextra -O2 -D_XOPEN_SOURCE_EXTENDED  pina_editor.c -pthread $$(pkg-config --cflags --libs ncursesw) -o pe
//
//
// (Not tested)
// Ubuntu:
//
//    sudo apt update
//    sudo apt install build-essential pkg-config libncursesw5-dev espeak-ng
//
// (Not tested)
// Raspberry Pi:
//
//     sudo apt update
//     sudo apt install build-essential pkg-config libncursesw5-dev espeak-ng
//
//     if espeak-ng is not available o Raspberry Pi use espeak
//
//          sudo apt install espeak
//
//
//  Build Ubuntu and  Raspberry Pi:
//     gcc -std=c11 -Wall -Wextra -O2 -D_XOPEN_SOURCE_EXTENDED pina_editor.c -pthread $(pkg-config --cflags --libs ncursesw) -o pe
//
//
// Run:   ./pina_editor.exe [-v voice] [file]
//        ./pe [-v voice] [file]
//
// Ctrl+Q Quit (twice if modified)
// Ctrl+H Help (this screen)
// Ctrl+P Speak cursor position (line/column)
// Ctrl+D Speak word at cursor
// Ctrl+O Open
// Ctrl+S Save As
// Ctrl+Z Undo
// Ctrl+U Redo
// Ctrl+E Speech on/off
// Ctrl+T Toggle echo: last character / last word
// Ctrl+Y Stop speech now
// Ctrl+L Speak current line (punctuation expanded)
// Ctrl+R Speak entire buffer (punctuation expanded)
// Ctrl+G Top of file
// Alt+J Bottom of file
// F6 Bottom of file
// Home or Ctrl+A Start of line
// End  or Ctrl+N End of line
// Ctrl+B Word back
// Ctrl+F Word forward
// Ctrl+K Selection start/end/clear
// F2 Select all
// Ctrl+W Copy selection (speaks copied text)
// Ctrl+X Cut selection (speaks cut text)
// Ctrl+V Paste
// Ctrl+/ Find text
// Ctrl+] Find next
// Ctrl+\ Find previous
//
// Esc to exit from search mode, open and save mode.
// Arrow keys: move and speak character under cursor.
//


#define _POSIX_C_SOURCE 200809L
// #define _XOPEN_SOURCE 700
// #define _XOPEN_SOURCE_EXTENDED 1

#include <ctype.h>
#include <errno.h>
#include <locale.h>


#include <locale.h>
#include <wchar.h>
#include <wctype.h>
#include <ncurses.h>


/*
#if defined(__has_include)
  #if __has_include(<ncursesw/ncurses.h>)
    #include <ncursesw/ncurses.h>
  #elif __has_include(<ncurses.h>)
    #include <ncurses.h>
  #elif __has_include(<curses.h>)
    #include <curses.h>
  #else
    #error "No ncurses headers found"
  #endif
#else
  #include <ncurses.h>
#endif

*/

#include <wchar.h>
#include <wctype.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#define TABSTOP 4
#define CTRL_KEY(k) ((k) & 0x1f)
#define SPEECH_Q_MAX 256
#define CLIP_MAX_BYTES (1024 * 1024)

// static const int SPEED_CHAR = 260;
static const int SPEED_CHAR = 460;
// static const int SPEED_TEXT = 170;
static const int SPEED_TEXT = 300;


// ---------------- Terminal safety ----------------

static struct termios g_orig_termios;
static bool g_have_orig = false;
static volatile sig_atomic_t g_exit_requested = 0;

static void save_termios(void) { if (tcgetattr(STDIN_FILENO, &g_orig_termios) == 0) g_have_orig = true; }
static void restore_termios(void) { if (g_have_orig) tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_termios); }
static void make_ctrl_keys_reliable(void) {
  struct termios t;
  if (tcgetattr(STDIN_FILENO, &t) != 0) return;
  t.c_iflag &= ~(IXON | IXOFF);
  t.c_lflag &= ~(IEXTEN);
  tcsetattr(STDIN_FILENO, TCSAFLUSH, &t);
}
static void on_signal(int sig) { (void)sig; g_exit_requested = 1; }

// ---------------- Text model ----------------

typedef struct { char *s; size_t len, cap; } Line;
typedef struct { Line *lines; size_t n, cap; } Buffer;
typedef struct { size_t y, x; } Pos;

static int pos_cmp(Pos a, Pos b) {
  if (a.y < b.y) return -1;
  if (a.y > b.y) return 1;
  if (a.x < b.x) return -1;
  if (a.x > b.x) return 1;
  return 0;
}

static void die(const char *msg) { endwin(); perror(msg); exit(1); }

static void line_init(Line *l) {
  l->cap = 16; l->len = 0;
  l->s = (char*)malloc(l->cap);
  if (!l->s) die("malloc");
  l->s[0] = '\0';
}
static void line_free(Line *l) { free(l->s); l->s=NULL; l->len=l->cap=0; }
static void line_reserve(Line *l, size_t need) {
  if (need <= l->cap) return;
  size_t nc = l->cap;
  while (nc < need) nc *= 2;
  char *ns = (char*)realloc(l->s, nc);
  if (!ns) die("realloc");
  l->s = ns; l->cap = nc;
}
static void line_insert_char(Line *l, size_t at, char c) {
  if (at > l->len) at = l->len;
  line_reserve(l, l->len + 2);
  memmove(l->s + at + 1, l->s + at, l->len - at + 1);
  l->s[at] = c;
  l->len++;
}
static void line_split(Line *l, size_t at, Line *out) {
  line_init(out);
  if (at > l->len) at = l->len;
  size_t tail = l->len - at;

  line_reserve(out, tail + 1);
  memcpy(out->s, l->s + at, tail);
  out->s[tail] = '\0';
  out->len = tail;

  l->len = at;
  l->s[at] = '\0';
}
static void line_append(Line *dst, const char *src, size_t n) {
  line_reserve(dst, dst->len + n + 1);
  memcpy(dst->s + dst->len, src, n);
  dst->len += n;
  dst->s[dst->len] = '\0';
}

static void buffer_init(Buffer *b) {
  b->cap = 8; b->n = 0;
  b->lines = (Line*)malloc(b->cap * sizeof(Line));
  if (!b->lines) die("malloc");
}
static void buffer_free(Buffer *b) {
  for (size_t i=0;i<b->n;i++) line_free(&b->lines[i]);
  free(b->lines);
  b->lines=NULL; b->n=b->cap=0;
}
static void buffer_reserve(Buffer *b, size_t need) {
  if (need <= b->cap) return;
  size_t nc = b->cap;
  while (nc < need) nc *= 2;
  Line *nl = (Line*)realloc(b->lines, nc * sizeof(Line));
  if (!nl) die("realloc");
  b->lines = nl; b->cap = nc;
}
static void buffer_insert_line(Buffer *b, size_t at, Line newline) {
  if (at > b->n) at = b->n;
  buffer_reserve(b, b->n + 1);
  memmove(&b->lines[at+1], &b->lines[at], (b->n - at) * sizeof(Line));
  b->lines[at] = newline;
  b->n++;
}
static Line buffer_remove_line(Buffer *b, size_t at) {
  Line removed = b->lines[at];
  memmove(&b->lines[at], &b->lines[at+1], (b->n - at - 1) * sizeof(Line));
  b->n--;
  return removed;
}

// ---------------- Speech ----------------

typedef struct { char *text; int speed; } SpeechItem;
typedef struct {
  pthread_t thr;
  pthread_mutex_t mu;
  pthread_cond_t cv;
  SpeechItem q[SPEECH_Q_MAX];
  int head, tail, count;
  bool running, enabled;
  pid_t current_pid;
  char voice[64];
} Speech;

static Speech SP;




static void speech_q_clear_locked(void) {
  while (SP.count > 0) {
    free(SP.q[SP.head].text);
    SP.q[SP.head].text = NULL;
    SP.head = (SP.head + 1) % SPEECH_Q_MAX;
    SP.count--;
  }
}

static void speech_enqueue_speed(const char *text, int speed) {
  if (!text || !*text) return;
  pthread_mutex_lock(&SP.mu);

  if (SP.count == SPEECH_Q_MAX) {
    free(SP.q[SP.head].text);
    SP.q[SP.head].text = NULL;
    SP.head = (SP.head + 1) % SPEECH_Q_MAX;
    SP.count--;
  }

  SP.q[SP.tail].text = strdup(text);
  SP.q[SP.tail].speed = speed;
  if (SP.q[SP.tail].text) {
    SP.tail = (SP.tail + 1) % SPEECH_Q_MAX;
    SP.count++;
    pthread_cond_signal(&SP.cv);
  }
  pthread_mutex_unlock(&SP.mu);
}

static void speak_char(const char *fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  speech_enqueue_speed(buf, SPEED_CHAR);
}
static void speak_text(const char *fmt, ...) {
  char buf[4096];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  speech_enqueue_speed(buf, SPEED_TEXT);
}
static void speak_text_raw(const char *s) { speech_enqueue_speed(s ? s : "", SPEED_TEXT); }

static SpeechItem speech_pop_blocking(void) {
  SpeechItem it={0};
  pthread_mutex_lock(&SP.mu);
  while (SP.running && SP.count == 0) pthread_cond_wait(&SP.cv, &SP.mu);
  if (!SP.running && SP.count == 0) { pthread_mutex_unlock(&SP.mu); return it; }
  it = SP.q[SP.head];
  SP.q[SP.head].text = NULL;
  SP.head = (SP.head + 1) % SPEECH_Q_MAX;
  SP.count--;
  pthread_mutex_unlock(&SP.mu);
  return it;
}

static void speech_spawn_one(const char *text, int speed) {
  int p[2];
  if (pipe(p) != 0) return;

  pid_t pid = fork();
  if (pid < 0) { close(p[0]); close(p[1]); return; }

  if (pid == 0) {
    close(p[1]);
    dup2(p[0], STDIN_FILENO);
    close(p[0]);
    char spd[16];
    snprintf(spd, sizeof(spd), "%d", speed);
    execlp("espeak-ng", "espeak-ng", "-v", SP.voice, "-s", spd, "--stdin", (char*)NULL);
    execlp("espeak",    "espeak",    "-v", SP.voice, "-s", spd, "--stdin", (char*)NULL);
    _exit(127);
  }

  close(p[0]);
  pthread_mutex_lock(&SP.mu);
  SP.current_pid = pid;
  pthread_mutex_unlock(&SP.mu);

  (void)write(p[1], text, strlen(text));
  (void)write(p[1], "\n", 1);
  close(p[1]);

  (void)waitpid(pid, NULL, 0);

  pthread_mutex_lock(&SP.mu);
  if (SP.current_pid == pid) SP.current_pid = 0;
  pthread_mutex_unlock(&SP.mu);
}

static void *speech_thread_main(void *arg) {
  (void)arg;
  while (1) {
    SpeechItem it = speech_pop_blocking();
    if (!it.text) break;
    pthread_mutex_lock(&SP.mu);
    bool enabled = SP.enabled;
    pthread_mutex_unlock(&SP.mu);
    if (enabled) speech_spawn_one(it.text, it.speed);
    free(it.text);
  }
  return NULL;
}

static void speech_stop_now(void) {
  pthread_mutex_lock(&SP.mu);
  if (SP.current_pid > 0) kill(SP.current_pid, SIGKILL);
  speech_q_clear_locked();
  pthread_mutex_unlock(&SP.mu);
}

static void speech_init(const char *voice) {
  memset(&SP, 0, sizeof(SP));
  pthread_mutex_init(&SP.mu, NULL);
  pthread_cond_init(&SP.cv, NULL);
  SP.running = true;
  SP.enabled = true;
  SP.current_pid = 0;
  snprintf(SP.voice, sizeof(SP.voice), "%s", voice ? voice : "en");
  pthread_create(&SP.thr, NULL, speech_thread_main, NULL);
}

static void speech_shutdown(void) {
  pthread_mutex_lock(&SP.mu);
  SP.running = false;
  pthread_cond_broadcast(&SP.cv);
  pthread_mutex_unlock(&SP.mu);

  pthread_join(SP.thr, NULL);
  speech_stop_now();
  pthread_cond_destroy(&SP.cv);
  pthread_mutex_destroy(&SP.mu);
}


static void speak_typed_ascii(int c);
static const char *cp_to_name(uint32_t cp);
static void insert_text_recorded(const char *text);
static void set_status(const char *fmt, ...);
static char *prompt_input(const char *prompt, const char *def);
static void editor_set_cursor(Pos p);



static void speak_typed_wchar(wchar_t wc) {
  if (wc < 128) { speak_typed_ascii((int)wc); return; }
  uint32_t cp = (uint32_t)wc;
  const char *name = cp_to_name(cp);
  if (name) { speak_char("%s", name); return; }

  char mb[MB_CUR_MAX + 1];
  mbstate_t st; memset(&st, 0, sizeof(st));
  size_t n = wcrtomb(mb, wc, &st);
  if (n == (size_t)-1) { speak_char("character"); return; }
  mb[n] = '\0';
  speak_char("%s", mb);
}

static void insert_wchar_recorded(wchar_t wc) {
  char mb[MB_CUR_MAX + 1];
  mbstate_t st; memset(&st, 0, sizeof(st));
  size_t n = wcrtomb(mb, wc, &st);
  if (n == (size_t)-1) return;
  mb[n] = '\0';
  insert_text_recorded(mb);
}


// ---------------- Clipboard ----------------

static char *g_clipboard = NULL;

static bool program_exists(const char *name) {
  const char *path = getenv("PATH");
  if (!path) return false;
  char *dup = strdup(path);
  if (!dup) return false;
  bool ok = false;
  for (char *p = dup; *p; ) {
    char *sep = strchr(p, ':');
    if (sep) *sep = '\0';
    char full[512];
    snprintf(full, sizeof(full), "%s/%s", p, name);
    if (access(full, X_OK) == 0) { ok = true; break; }
    if (!sep) break;
    p = sep + 1;
  }
  free(dup);
  return ok;
}

static void system_clipboard_set(const char *text) {
  if (!text) return;

  const char *cmd=NULL, *a0=NULL, *a1=NULL, *a2=NULL;
  if (program_exists("wl-copy")) { cmd="wl-copy"; a0="wl-copy"; }
  else if (program_exists("xclip")) { cmd="xclip"; a0="xclip"; a1="-selection"; a2="clipboard"; }
  else if (program_exists("xsel"))  { cmd="xsel";  a0="xsel";  a1="--clipboard"; a2="--input"; }
  else if (program_exists("pbcopy")){ cmd="pbcopy"; a0="pbcopy"; }
  else return;

  int p[2];
  if (pipe(p) != 0) return;

  pid_t pid = fork();
  if (pid < 0) { close(p[0]); close(p[1]); return; }
  if (pid == 0) {
    close(p[1]);
    dup2(p[0], STDIN_FILENO);
    close(p[0]);
    if (strcmp(cmd, "xclip") == 0) execlp(cmd, a0, a1, a2, (char*)NULL);
    else if (strcmp(cmd, "xsel") == 0) execlp(cmd, a0, a1, a2, (char*)NULL);
    else execlp(cmd, a0, (char*)NULL);
    _exit(127);
  }

  close(p[0]);
  (void)write(p[1], text, strlen(text));
  close(p[1]);
  (void)waitpid(pid, NULL, 0);
}

static char *read_all_from_fd(int fd, size_t cap_limit) {
  size_t cap=4096, len=0;
  char *buf=(char*)malloc(cap);
  if (!buf) return NULL;

  while (1) {
    if (len + 2048 > cap) {
      size_t nc = cap * 2;
      if (nc > cap_limit) nc = cap_limit;
      if (nc <= cap) break;
      char *nb = (char*)realloc(buf, nc);
      if (!nb) break;
      buf = nb; cap = nc;
    }
    ssize_t r = read(fd, buf + len, cap - len);
    if (r <= 0) break;
    len += (size_t)r;
    if (len >= cap_limit) break;
  }

  while (len > 0 && (buf[len-1]=='\n' || buf[len-1]=='\r')) len--;
  buf[len] = '\0';
  return buf;
}

static char *system_clipboard_get(void) {
  const char *cmd=NULL, *a0=NULL, *a1=NULL, *a2=NULL, *a3=NULL;
  if (program_exists("wl-paste")) { cmd="wl-paste"; a0="wl-paste"; a1="--no-newline"; }
  else if (program_exists("xclip")) { cmd="xclip"; a0="xclip"; a1="-selection"; a2="clipboard"; a3="-o"; }
  else if (program_exists("xsel"))  { cmd="xsel";  a0="xsel";  a1="--clipboard"; a2="--output"; }
  else if (program_exists("pbpaste")){ cmd="pbpaste"; a0="pbpaste"; }
  else return NULL;

  int p[2];
  if (pipe(p) != 0) return NULL;

  pid_t pid = fork();
  if (pid < 0) { close(p[0]); close(p[1]); return NULL; }
  if (pid == 0) {
    close(p[0]);
    dup2(p[1], STDOUT_FILENO);
    close(p[1]);
    if (strcmp(cmd, "wl-paste") == 0) execlp(cmd, a0, a1, (char*)NULL);
    else if (strcmp(cmd, "xclip") == 0) execlp(cmd, a0, a1, a2, a3, (char*)NULL);
    else if (strcmp(cmd, "xsel") == 0) execlp(cmd, a0, a1, a2, (char*)NULL);
    else execlp(cmd, a0, (char*)NULL);
    _exit(127);
  }

  close(p[1]);
  char *out = read_all_from_fd(p[0], CLIP_MAX_BYTES);
  close(p[0]);
  (void)waitpid(pid, NULL, 0);
  return out;
}

static void clipboard_set(const char *text) {
  free(g_clipboard);
  g_clipboard = text ? strdup(text) : NULL;
  if (text) system_clipboard_set(text);
}

// ---------------- Undo/Redo ----------------

typedef enum { ACT_INSERT, ACT_DELETE, ACT_GROUP } ActionType;

typedef struct Action Action;
struct Action {
  ActionType type;
  Pos pos;
  char *text;
  Action *kids;
  size_t nkids;
};

typedef struct { Action *a; size_t n, cap; } ActionStack;

static void action_free(Action *x) {
  if (!x) return;
  free(x->text); x->text=NULL;
  if (x->kids) {
    for (size_t i=0;i<x->nkids;i++) action_free(&x->kids[i]);
    free(x->kids);
  }
  x->kids=NULL; x->nkids=0;
}

static void stack_init(ActionStack *s) { s->a=NULL; s->n=0; s->cap=0; }
static void stack_clear(ActionStack *s) {
  for (size_t i=0;i<s->n;i++) action_free(&s->a[i]);
  free(s->a);
  s->a=NULL; s->n=s->cap=0;
}
static void stack_push(ActionStack *s, Action x) {
  if (s->n + 1 > s->cap) {
    size_t nc = s->cap ? s->cap * 2 : 64;
    Action *na = (Action*)realloc(s->a, nc * sizeof(Action));
    if (!na) die("realloc");
    s->a = na; s->cap = nc;
  }
  s->a[s->n++] = x;
}
static bool stack_pop(ActionStack *s, Action *out) {
  if (s->n == 0) return false;
  *out = s->a[--s->n];
  return true;
}

static Pos advance_pos(Pos p, const char *text) {
  for (const char *q=text; q && *q; q++) {
    if (*q=='\n') { p.y++; p.x=0; }
    else p.x++;
  }
  return p;
}

// ---------------- UTF-8 helpers (movement + cursor char) ----------------


typedef struct { bool is_key; int key; wchar_t ch; } KeyEv;

static bool read_keyev(KeyEv *ev) {
  wint_t w;
  int r = wget_wch(stdscr, &w);
  if (r == ERR) return false;
  if (r == KEY_CODE_YES) {
    ev->is_key = true;
    ev->key = (int)w;
    ev->ch = 0;
  } else {
    ev->is_key = false;
    ev->ch = (wchar_t)w;
    ev->key = (int)ev->ch; // control chars still work
  }
  return true;
}


static size_t utf8_next(const unsigned char *s, uint32_t *cp_out) {
  unsigned char c=s[0];
  if (c < 0x80) { *cp_out = c; return 1; }
  if ((c & 0xE0) == 0xC0) {
    unsigned char c1=s[1];
    if ((c1 & 0xC0) != 0x80) { *cp_out=c; return 1; }
    *cp_out = ((uint32_t)(c & 0x1F) << 6) | (uint32_t)(c1 & 0x3F);
    return 2;
  }
  if ((c & 0xF0) == 0xE0) {
    unsigned char c1=s[1], c2=s[2];
    if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) { *cp_out=c; return 1; }
    *cp_out = ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)(c1 & 0x3F) << 6) | (uint32_t)(c2 & 0x3F);
    return 3;
  }
  if ((c & 0xF8) == 0xF0) {
    unsigned char c1=s[1], c2=s[2], c3=s[3];
    if ((c1 & 0xC0)!=0x80 || (c2 & 0xC0)!=0x80 || (c3 & 0xC0)!=0x80) { *cp_out=c; return 1; }
    *cp_out = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)(c1 & 0x3F) << 12) |
              ((uint32_t)(c2 & 0x3F) << 6) | (uint32_t)(c3 & 0x3F);
    return 4;
  }
  *cp_out = c;
  return 1;
}
static bool utf8_is_cont(unsigned char c) { return (c & 0xC0) == 0x80; }

static size_t utf8_prev_start(const char *s, size_t i) {
  if (i == 0) return 0;
  size_t j = i - 1;
  while (j > 0 && utf8_is_cont((unsigned char)s[j])) j--;
  return j;
}
static size_t utf8_len_at(const char *p) {
  uint32_t cp=0;
  return utf8_next((const unsigned char*)p, &cp);
}

static int cp_display_width(uint32_t cp, int col) {
  if (cp == '\t') return TABSTOP - (col % TABSTOP);
  wchar_t wc = (wchar_t)cp;
  int w = wcwidth(wc);
  if (w < 1) w = 1;
  return w;
}

static size_t line_col_from_byte(const Line *l, size_t byte_index) {
  if (!l) return 0;
  if (byte_index > l->len) byte_index = l->len;
  size_t i = 0, col = 0;
  while (i < byte_index) {
    uint32_t cp = 0;
    size_t n = utf8_next((const unsigned char*)l->s + i, &cp);
    col += (size_t)cp_display_width(cp, (int)col);
    i += n;
  }
  return col;
}

static size_t line_byte_from_col(const Line *l, size_t col_target) {
  if (!l) return 0;
  size_t i = 0, col = 0;
  while (i < l->len) {
    uint32_t cp = 0;
    size_t n = utf8_next((const unsigned char*)l->s + i, &cp);
    int w = cp_display_width(cp, (int)col);
    if (col + (size_t)w > col_target) break;
    col += (size_t)w;
    i += n;
  }
  return i;
}

static void add_wchar_attr(wchar_t wc, attr_t attr) {
  cchar_t cc;
  wchar_t wstr[2] = { wc, 0 };
  setcchar(&cc, wstr, attr, 0, NULL);
  add_wch(&cc);
}


// ---------------- Punctuation/accents naming table ----------------

typedef struct { uint32_t cp; const char *name; } CpName;
static const CpName CP_NAMES[] = {
  { '|', "pipe" }, { '\\', "backslash" }, { '!', "exclamation mark" },
  { '"', "double quote" }, { '@', "at sign" }, { '#', "hash" },
  { '$', "dollar sign" }, { '%', "percent" }, { '&', "ampersand" },
  { '/', "slash" }, { '(', "left parenthesis" }, { ')', "right parenthesis" },
  { '[', "left bracket" }, { ']', "right bracket" },
  { '{', "left brace" }, { '}', "right brace" },
  { '=', "equals" }, { '?', "question mark" }, { '\'', "apostrophe" },
  { '+', "plus" }, { '*', "asterisk" },
  { '`', "grave accent" }, { '~', "tilde" }, { '^', "caret" },
  { '-', "hyphen" }, { '_', "underscore" },
  { '.', "dot" }, { ':', "colon" }, { ',', "comma" }, { ';', "semicolon" },
  { '<', "less than" }, { '>', "greater than" }, { ' ', "space" }, { '\t', "tab" },

  { 0x00A3, "pound sign" }, { 0x00A7, "section sign" },
  { 0x00BB, "right guillemet" }, { 0x00AB, "left guillemet" },
  { 0x00B4, "acute accent" }, { 0x00BA, "masculine ordinal" }, { 0x00AA, "feminine ordinal" },

  { 0x00E7, "c cedilla" }, { 0x00E3, "a tilde" }, { 0x00F5, "o tilde" },
  { 0x00E2, "a circumflex" }, { 0x00EA, "e circumflex" }, { 0x00EE, "i circumflex" },
  { 0x00F4, "o circumflex" }, { 0x00E1, "a acute" }, { 0x00E0, "a grave" },
  { 0x00E8, "e grave" }, { 0x00E9, "e acute" }, { 0x00EC, "i grave" },
  { 0x00ED, "i acute" }, { 0x00F2, "o grave" }, { 0x00F3, "o acute" },
  { 0x00F9, "u grave" }, { 0x00FA, "u acute" }, { 0x00DA, "capital u acute" },

  { 0, NULL }
};

static const char *cp_to_name(uint32_t cp) {
  for (int i=0; CP_NAMES[i].name; i++) if (CP_NAMES[i].cp == cp) return CP_NAMES[i].name;
  return NULL;
}

static char *expand_for_speech(const char *s) {
  if (!s) return strdup("");
  size_t cap=256, len=0;
  char *out=(char*)malloc(cap);
  if (!out) return strdup("");
  out[0]='\0';

  const unsigned char *p=(const unsigned char*)s;
  while (*p) {
    uint32_t cp=0;
    size_t n = utf8_next(p, &cp);

    if (cp == '\t') {
      const char *name="tab";
      size_t need=strlen(name)+3;
      while (len + need + 1 > cap) cap*=2, out=(char*)realloc(out,cap);
      out[len++]=' ';
      memcpy(out+len,name,strlen(name)); len+=strlen(name);
      out[len++]=' ';
      out[len]='\0';
      p += n;
      continue;
    }

    if (cp < 128 && (isalnum((int)cp) || cp==' ')) {
      if (len + 2 > cap) cap*=2, out=(char*)realloc(out,cap);
      out[len++] = (char)cp;
      out[len] = '\0';
      p += n;
      continue;
    }

    const char *name = cp_to_name(cp);
    if (name) {
      size_t need=strlen(name)+3;
      while (len + need + 1 > cap) cap*=2, out=(char*)realloc(out,cap);
      out[len++]=' ';
      memcpy(out+len,name,strlen(name)); len+=strlen(name);
      out[len++]=' ';
      out[len]='\0';
      p += n;
      continue;
    }

    if (cp < 128 && ispunct((int)cp)) {
      const char *sym="symbol";
      size_t need=strlen(sym)+3;
      while (len + need + 1 > cap) cap*=2, out=(char*)realloc(out,cap);
      out[len++]=' ';
      memcpy(out+len,sym,strlen(sym)); len+=strlen(sym);
      out[len++]=' ';
      out[len]='\0';
      p += n;
      continue;
    }

    while (len + n + 1 > cap) cap*=2, out=(char*)realloc(out,cap);
    memcpy(out+len,p,n); len+=n;
    out[len]='\0';
    p += n;
  }
  return out;
}

// ---------------- Editor ----------------

typedef enum { ECHO_CHAR=0, ECHO_WORD=1 } EchoMode;

typedef struct {
  Buffer buf;
  size_t cx, cy;
  size_t rowoff, coloff;
  int screenrows, screencols;

  bool dirty;
  int quit_confirm;
  char *filename;

  bool selecting;
  bool have_selection;
  Pos sel_start, sel_end;

  EchoMode echo_mode;

  ActionStack undo, redo;
  bool in_undo_redo;
  bool suppress_record;

  char status[256];

  // Find (search)
  char *find_query;
  bool have_match;
  Pos match_start;
  size_t match_len;

} Editor;

static Editor E;


static bool line_find_forward(const Line *l, size_t from, const char *needle, size_t *outx) {
  if (!l || !needle || !*needle) return false;
  if (from > l->len) from = l->len;
  const char *p = strstr(l->s + from, needle);
  if (!p) return false;
  *outx = (size_t)(p - l->s);
  return true;
}

static bool line_find_backward(const Line *l, size_t before, const char *needle, size_t *outx) {
  if (!l || !needle || !*needle) return false;
  if (before > l->len) before = l->len;
  size_t nlen = strlen(needle);
  size_t best = (size_t)-1;

  const char *p = l->s;
  while (1) {
    const char *q = strstr(p, needle);
    if (!q) break;
    size_t idx = (size_t)(q - l->s);
    if (idx + nlen <= before) best = idx;
    p = q + 1;
  }
  if (best == (size_t)-1) return false;
  *outx = best;
  return true;
}

static bool editor_find_next(bool forward) {
  if (!E.find_query || !E.find_query[0]) {
    set_status("Find: no query");
    speak_text("no search query");
    return false;
  }

  if (forward) {
      speak_text("next");
  } else {
      speak_text("previous");
  }

  size_t nlen = strlen(E.find_query);

  size_t y = E.cy;
  size_t x = E.cx;

  // If we already have a match, next search starts after it (or before it for previous)
  if (E.have_match) {
    y = E.match_start.y;
    if (forward) x = E.match_start.x + nlen;
    else x = E.match_start.x;
  }

  // Forward search with wrap
  if (forward) {
    for (size_t pass = 0; pass < 2; pass++) {
      for (size_t yy = y; yy < E.buf.n; yy++) {
        Line *l = &E.buf.lines[yy];
        size_t from = (yy == y ? x : 0);
        size_t fx;
        if (line_find_forward(l, from, E.find_query, &fx)) {
          E.have_match = true;
          E.match_start = (Pos){ yy, fx };
          E.match_len = nlen;
          editor_set_cursor(E.match_start);
          set_status("Found: Ln %zu Col %zu", yy + 1, fx + 1);
          speak_text("found line %zu column %zu", yy + 1, fx + 1);
          speak_text("%s", E.find_query);
          return true;
        }
      }
      y = 0; x = 0; // wrap
    }
  } else {
    // Backward search with wrap
    for (size_t pass = 0; pass < 2; pass++) {
      for (size_t yy = y + 1; yy-- > 0; ) {
        Line *l = &E.buf.lines[yy];
        size_t before = (yy == y ? x : l->len);
        size_t fx;
        if (line_find_backward(l, before, E.find_query, &fx)) {
          E.have_match = true;
          E.match_start = (Pos){ yy, fx };
          E.match_len = nlen;
          editor_set_cursor(E.match_start);
          set_status("Found: Ln %zu Col %zu", yy + 1, fx + 1);
          speak_text("found line %zu column %zu", yy + 1, fx + 1);

          speak_text("%s", E.find_query);
          return true;
        }
        if (yy == 0) break;
      }
      y = E.buf.n ? (E.buf.n - 1) : 0;
      x = E.buf.n ? E.buf.lines[y].len : 0;
    }
  }

  E.have_match = false;
  set_status("Not found: %s", E.find_query);
  speak_text("not found");
  return false;
}

static void do_find_prompt(void) {
  speak_text("find");
  char *q = prompt_input("Find: ", E.find_query);
  if (!q) return;
  free(E.find_query);
  E.find_query = q;
  E.have_match = false;
  editor_find_next(true);
}

static bool is_search_match(size_t y, size_t x) {
  if (!E.have_match) return false;
  if (y != E.match_start.y) return false;
  return (x >= E.match_start.x) && (x < (E.match_start.x + E.match_len));
}


static void set_status(const char *fmt, ...) {
  va_list ap; va_start(ap, fmt);
  vsnprintf(E.status, sizeof(E.status), fmt, ap);
  va_end(ap);
}

static Line *curline(void) {
  if (E.buf.n==0) return NULL;
  if (E.cy >= E.buf.n) E.cy = E.buf.n - 1;
  return &E.buf.lines[E.cy];
}

static void clamp_cursor(void) {
  if (E.buf.n==0) { E.cx=E.cy=0; return; }
  if (E.cy >= E.buf.n) E.cy = E.buf.n - 1;
  Line *l=curline();
  if (l && E.cx > l->len) E.cx = l->len;
}

static void editor_set_cursor(Pos p) { E.cy=p.y; E.cx=p.x; clamp_cursor(); }

static bool is_word_char(unsigned char c) { return isalnum(c) || c=='_'; }
static bool is_backspace_key(int k) { return k==KEY_BACKSPACE || k==127; } // Ctrl+H is help

// selection helpers
static void selection_normalized(Pos *a, Pos *b) {
  *a=E.sel_start; *b=E.sel_end;
  if (pos_cmp(*a,*b) > 0) { Pos t=*a; *a=*b; *b=t; }
}
static bool selection_has_text(void) {
  if (!E.have_selection) return false;
  Pos a,b; selection_normalized(&a,&b);
  return pos_cmp(a,b) != 0;
}
static bool is_selected(size_t y, size_t x) {
  if (!E.have_selection) return false;
  Pos a,b; selection_normalized(&a,&b);
  Pos p=(Pos){y,x};
  return pos_cmp(a,p) <= 0 && pos_cmp(p,b) < 0;
}
static void selection_update_end(void) {
  if (E.selecting) { E.sel_end=(Pos){E.cy,E.cx}; E.have_selection=true; }
}

// extract / delete ranges
static char *buffer_extract_range(Pos a, Pos b) {
  if (pos_cmp(a,b)==0) return strdup("");
  if (pos_cmp(a,b)>0) { Pos t=a; a=b; b=t; }

  size_t cap=256, len=0;
  char *out=(char*)malloc(cap);
  if (!out) return NULL;
  out[0]='\0';

  for (size_t y=a.y; y<=b.y && y<E.buf.n; y++) {
    Line *l=&E.buf.lines[y];
    size_t startx = (y==a.y)? a.x : 0;
    size_t endx   = (y==b.y)? b.x : l->len;
    if (startx > l->len) startx=l->len;
    if (endx > l->len) endx=l->len;

    size_t chunk = (endx>startx)? (endx-startx) : 0;
    while (len + chunk + 2 > cap) { cap*=2; out=(char*)realloc(out,cap); if(!out) return NULL; }
    if (chunk) { memcpy(out+len, l->s+startx, chunk); len += chunk; }
    if (y != b.y) out[len++] = '\n';
    out[len]='\0';
  }
  return out;
}

static void buffer_delete_range(Pos a, Pos b) {
  if (pos_cmp(a,b)==0) return;
  if (pos_cmp(a,b)>0) { Pos t=a; a=b; b=t; }
  if (a.y>=E.buf.n || b.y>=E.buf.n) return;

  if (a.y==b.y) {
    Line *l=&E.buf.lines[a.y];
    if (a.x>l->len) a.x=l->len;
    if (b.x>l->len) b.x=l->len;
    if (b.x>a.x) {
      memmove(l->s+a.x, l->s+b.x, l->len-b.x+1);
      l->len -= (b.x-a.x);
    }
  } else {
    Line *start=&E.buf.lines[a.y];
    Line *end=&E.buf.lines[b.y];
    if (a.x>start->len) a.x=start->len;
    if (b.x>end->len) b.x=end->len;

    size_t suffix_len = end->len - b.x;
    char *suffix = end->s + b.x;

    start->len=a.x; start->s[a.x]='\0';
    line_append(start, suffix, suffix_len);

    size_t to_remove = b.y - a.y;
    for (size_t i=0;i<to_remove;i++) {
      Line rem = buffer_remove_line(&E.buf, a.y+1);
      line_free(&rem);
    }
  }

  editor_set_cursor(a);
  E.dirty=true;
}

static void editor_insert_string_no_record(const char *s) {
  if (!s) return;
  for (const char *p=s; *p; p++) {
    if (*p=='\n') {
      Line *l=curline(); if (!l) continue;
      Line newl; line_split(l, E.cx, &newl);
      buffer_insert_line(&E.buf, E.cy+1, newl);
      E.cy++; E.cx=0;
      E.dirty=true;
    } else {
      Line *l=curline(); if (!l) continue;
      line_insert_char(l, E.cx, *p);
      E.cx++;
      E.dirty=true;
    }
  }
}

// record actions
static void record_action(Action a) {
  if (E.in_undo_redo || E.suppress_record) { action_free(&a); return; }
  stack_push(&E.undo, a);
  stack_clear(&E.redo);
}
static Action make_insert_action(Pos p, const char *text) { Action a={0}; a.type=ACT_INSERT; a.pos=p; a.text=strdup(text?text:""); return a; }
static Action make_delete_action(Pos p, const char *text) { Action a={0}; a.type=ACT_DELETE; a.pos=p; a.text=strdup(text?text:""); return a; }
static Action make_group_action(Action *kids, size_t nk) { Action g={0}; g.type=ACT_GROUP; g.kids=kids; g.nkids=nk; return g; }

static void apply_insert(Pos p, const char *text) { editor_set_cursor(p); editor_insert_string_no_record(text); }
static void apply_delete(Pos p, const char *text) { editor_set_cursor(p); Pos end=advance_pos(p,text); buffer_delete_range(p,end); }

static void action_undo(Action *a);
static void action_redo(Action *a);

static void action_undo(Action *a) {
  if (!a) return;
  if (a->type==ACT_INSERT) apply_delete(a->pos, a->text);
  else if (a->type==ACT_DELETE) apply_insert(a->pos, a->text);
  else if (a->type==ACT_GROUP) for (size_t i=a->nkids; i-- > 0; ) action_undo(&a->kids[i]);
}
static void action_redo(Action *a) {
  if (!a) return;
  if (a->type==ACT_INSERT) apply_insert(a->pos, a->text);
  else if (a->type==ACT_DELETE) apply_delete(a->pos, a->text);
  else if (a->type==ACT_GROUP) for (size_t i=0;i<a->nkids;i++) action_redo(&a->kids[i]);
}
static void do_undo(void) {
  Action a;
  if (!stack_pop(&E.undo, &a)) { speak_text("nothing to undo"); set_status("Nothing to undo"); return; }
  E.in_undo_redo=true; action_undo(&a); E.in_undo_redo=false;
  stack_push(&E.redo, a);
  speak_text("undo");
}
static void do_redo(void) {
  Action a;
  if (!stack_pop(&E.redo, &a)) { speak_text("nothing to redo"); set_status("Nothing to redo"); return; }
  E.in_undo_redo=true; action_redo(&a); E.in_undo_redo=false;
  stack_push(&E.undo, a);
  speak_text("redo");
}

// ---------------- Gutter ----------------

static int digits_of(size_t n) { int d=1; while (n>=10) { n/=10; d++; } return d; }
static int gutter_width(void) {
  size_t last = (E.buf.n==0)? 1 : E.buf.n;
  int w = digits_of(last) + 2;
  if (w < 4) w = 4;
  if (w > 16) w = 16;
  return w;
}

// ---------------- Speaking helpers ----------------

static void speak_typed_ascii(int c) {
  if (c==' ') { speak_char("space"); return; }
  if (c=='\t') { speak_char("tab"); return; }
  if (isalpha((unsigned char)c) && isupper((unsigned char)c)) { speak_char("capital %c", (char)tolower((unsigned char)c)); return; }
  if (isalnum((unsigned char)c)) { speak_char("%c", (char)c); return; }
  const char *name = cp_to_name((uint32_t)(unsigned char)c);
  if (name) speak_char("%s", name);
  else speak_char("symbol");
}

static void speak_char_at_cursor(void) {
  Line *l = curline();
  if (!l) { speak_char("blank"); return; }
  if (E.cx >= l->len) { speak_char("end of line"); return; }

  const char *p = l->s + E.cx;

  uint32_t cp=0;
  size_t n = utf8_next((const unsigned char*)p, &cp);

  const char *name = cp_to_name(cp);
  if (name) { speak_char("%s", name); return; }

  if (cp < 128) {
    unsigned char c = (unsigned char)cp;
    if (isalpha(c) && isupper(c)) speak_char("capital %c", (char)tolower(c));
    else if (isprint(c)) speak_char("%c", (char)c);
    else speak_char("character");
    return;
  }

  // speak the UTF-8 character itself (fast), if not in name table
  char tmp[8];
  if (n > sizeof(tmp)-1) n = sizeof(tmp)-1;
  memcpy(tmp, p, n);
  tmp[n] = '\0';
  speak_char("%s", tmp);
}

// Forward declaration (needed because arrow_move_and_speak uses it)
static void editor_move_cursor_utf8(int key);

static void arrow_move_and_speak(int key) {
  // Save old position + old line length (for detecting "no move" and boundaries)
  size_t oldy = E.cy, oldx = E.cx;
  size_t lasty = (E.buf.n == 0) ? 0 : (E.buf.n - 1);

  size_t oldlen = 0;
  Line *oldl = curline();
  if (oldl) oldlen = oldl->len;

  // Move
  editor_move_cursor_utf8(key);

  // New state
  Line *l = curline();
  size_t linelen = l ? l->len : 0;

  // bool at_bof_line = (E.cy == 0);
  // bool at_eof_line = (E.buf.n > 0 && E.cy == lasty);

  bool at_bof_pos = (E.cy == 0 && E.cx == 0);
  bool at_eof_pos = (E.buf.n > 0 && E.cy == lasty && E.cx == linelen);

  bool at_bol = (E.cx == 0);
  bool at_eol = (E.cx == linelen);

  // If user tries to move past file bounds (UP at first line / DOWN at last line)
  if (key == KEY_UP && oldy == 0 && E.cy == 0) {
    speak_text("begin of file");
    if (!at_eol) speak_char_at_cursor(); else speak_text("blank");
    return;
  }
  if (key == KEY_DOWN && oldy == lasty && E.cy == lasty) {
    speak_text("end of file");
    if (!at_eol) speak_char_at_cursor();
    return;
  }

  // If user tries LEFT at absolute BOF (no movement)
  if (key == KEY_LEFT && oldy == 0 && oldx == 0 && at_bof_pos) {
    speak_text("begin of file");
    if (!at_eol) speak_char_at_cursor(); else speak_text("blank");
    return;
  }

  // If user tries RIGHT at absolute EOF position (no movement)
  if (key == KEY_RIGHT && oldy == lasty && oldx == oldlen && E.cy == lasty && E.cx == oldlen) {
    speak_text("end of file");
    return;
  }

  // Special: one-line empty file => BOF and EOF are same place
  if (at_bof_pos && at_eof_pos) {
    if (key == KEY_RIGHT || key == KEY_DOWN) speak_text("end of file");
    else speak_text("begin of file");
    return;
  }

  // Announce BOF/EOF positions if we land there
  if (at_bof_pos) {
    speak_text("begin of file");
    if (!at_eol) speak_char_at_cursor(); else speak_text("blank");
    return;
  }
  if (at_eof_pos) {
    speak_text("end of file");
    return;
  }

  // Announce begin/end of line when we land there (from somewhere else)
  if (at_bol && oldx != 0) {
    speak_text("begin of line");
    if (!at_eol) speak_char_at_cursor(); else speak_text("blank");
    return;
  }
  if (at_eol && oldx != linelen) {
    speak_text("end of line");
    return;
  }

  // Default: speak the character under the cursor
  speak_char_at_cursor();
}


static char *word_before_cursor(const Line *l, size_t pos_exclusive) {
  if (!l) return NULL;
  if (pos_exclusive > l->len) pos_exclusive = l->len;
  if (pos_exclusive==0) return NULL;
  size_t end = pos_exclusive;
  while (end>0 && isspace((unsigned char)l->s[end-1])) end--;
  if (end==0) return NULL;
  size_t start=end;
  while (start>0 && is_word_char((unsigned char)l->s[start-1])) start--;
  if (start==end) return NULL;
  size_t n=end-start;
  char *w=(char*)malloc(n+1);
  if (!w) return NULL;
  memcpy(w, l->s+start, n);
  w[n]='\0';
  return w;
}

static char *word_at_cursor(const Line *l, size_t cx) {
  if (!l || l->len==0) return NULL;
  if (cx >= l->len && cx>0) cx = l->len - 1;

  // if cursor is on whitespace, move right to next word if possible, else left
  size_t i = cx;
  if (i < l->len && isspace((unsigned char)l->s[i])) {
    size_t j=i;
    while (j < l->len && isspace((unsigned char)l->s[j])) j++;
    if (j < l->len) i = j;
    else {
      j = i;
      while (j > 0 && isspace((unsigned char)l->s[j-1])) j--;
      if (j == 0) return NULL;
      i = j-1;
    }
  }

  if (i >= l->len || !is_word_char((unsigned char)l->s[i])) return NULL;

  size_t start=i;
  while (start>0 && is_word_char((unsigned char)l->s[start-1])) start--;
  size_t end=i;
  while (end<l->len && is_word_char((unsigned char)l->s[end])) end++;

  if (end<=start) return NULL;
  size_t n=end-start;
  char *w=(char*)malloc(n+1);
  if (!w) return NULL;
  memcpy(w, l->s+start, n);
  w[n]='\0';
  return w;
}

static void speak_line_expanded(const Line *l) {
  if (!l) { speak_text("blank line"); return; }

  size_t tabs=0, spaces=0, i=0;
  while (i<l->len && (l->s[i]=='\t' || l->s[i]==' ')) {
    if (l->s[i]=='\t') tabs++; else spaces++;
    i++;
  }

  const char *rest = (i<l->len)? (l->s+i) : "";
  char *expanded = expand_for_speech(rest);
  if (!expanded) expanded = strdup("");

  char prefix[256]; prefix[0]='\0';
  if (tabs>0 && spaces>0) snprintf(prefix,sizeof(prefix),"%zu tabs %zu spaces. ",tabs,spaces);
  else if (tabs>0) snprintf(prefix,sizeof(prefix),"%zu tabs. ",tabs);
  else if (spaces>0) snprintf(prefix,sizeof(prefix),"%zu spaces. ",spaces);

  size_t need = strlen(prefix) + strlen(expanded) + 32;
  char *msg=(char*)malloc(need);
  if (!msg) { speak_text("%s", prefix); speak_text_raw(expanded); free(expanded); return; }
  if (expanded[0]=='\0') snprintf(msg, need, "%sblank line", prefix);
  else snprintf(msg, need, "%s%s", prefix, expanded);

  speak_text_raw(msg);
  free(msg);
  free(expanded);
}

static void speak_clip_text_expanded(const char *txt) {
  if (!txt || !*txt) { speak_text("empty"); return; }
  char *exp = expand_for_speech(txt);
  if (!exp) { speak_text("%s", txt); return; }
  speak_text_raw(exp);
  free(exp);
}

// ---------------- Selection / clipboard ----------------

static void selection_toggle(void) {
  if (!E.have_selection && !E.selecting) {
    E.sel_start=(Pos){E.cy,E.cx};
    E.sel_end  =(Pos){E.cy,E.cx};
    E.selecting=true;
    E.have_selection=true;
    set_status("Selection started");
    speak_text("selection start");
    return;
  }
  if (E.selecting) {
    E.selecting=false;
    set_status("Selection ended");
    speak_text("selection end");
    return;
  }
  E.have_selection=false;
  E.selecting=false;
  set_status("Selection cleared");
  speak_text("selection cleared");
}

static void selection_select_all(void) {
  if (E.buf.n == 0) {
    E.have_selection = false;
    E.selecting = false;
    set_status("Nothing to select");
    speak_text("nothing to select");
    return;
  }

  E.sel_start = (Pos){0, 0};

  size_t lasty = E.buf.n - 1;
  size_t lastx = E.buf.lines[lasty].len;

  E.sel_end = (Pos){lasty, lastx};

  E.have_selection = true;
  E.selecting = false;   // fixed selection (not “dragging”)

  set_status("Selected all");
  speak_text("select all");
}



static void delete_range_recorded(Pos a, Pos b) {
  char *txt = buffer_extract_range(a,b);
  if (!txt) return;
  E.suppress_record=true;
  buffer_delete_range(a,b);
  E.suppress_record=false;
  record_action(make_delete_action(a, txt));
  free(txt);
}

static void replace_range_with_text_group(Pos a, Pos b, const char *insert) {
  char *deleted = buffer_extract_range(a,b);
  if (!deleted) return;

  Action *kids=(Action*)calloc(2,sizeof(Action));
  if (!kids) { free(deleted); return; }
  kids[0] = make_delete_action(a, deleted);
  kids[1] = make_insert_action(a, insert);

  E.suppress_record=true;
  buffer_delete_range(a,b);
  editor_set_cursor(a);
  editor_insert_string_no_record(insert);
  E.suppress_record=false;

  record_action(make_group_action(kids, 2));
  free(deleted);

  E.have_selection=false;
  E.selecting=false;
}

static void copy_or_cut(bool cut) {
  if (!selection_has_text()) { speak_text("no selection"); set_status("No selection"); return; }
  Pos a,b; selection_normalized(&a,&b);
  char *txt = buffer_extract_range(a,b);
  if (!txt) { speak_text("copy failed"); set_status("Copy failed"); return; }

  clipboard_set(txt);

  if (cut) {
    delete_range_recorded(a,b);
    set_status("Cut to clipboard");
    speak_text("cut");
  } else {
    set_status("Copied to clipboard");
    speak_text("copied");
  }

  speak_clip_text_expanded(txt);
  free(txt);

  E.have_selection=false;
  E.selecting=false;
}

static void paste_clipboard(void) {
  if (!g_clipboard || !g_clipboard[0]) {
    char *sys = system_clipboard_get();
    if (sys && sys[0]) clipboard_set(sys);
    free(sys);
  }
  if (!g_clipboard || !g_clipboard[0]) { speak_text("clipboard empty"); set_status("Clipboard empty"); return; }

  if (selection_has_text()) {
    Pos a,b; selection_normalized(&a,&b);
    replace_range_with_text_group(a,b,g_clipboard);
    speak_text("paste");
    set_status("Pasted (replaced selection)");
    return;
  }

  Pos start=(Pos){E.cy,E.cx};
  E.suppress_record=true;
  editor_insert_string_no_record(g_clipboard);
  E.suppress_record=false;
  record_action(make_insert_action(start, g_clipboard));
  speak_text("paste");
  set_status("Pasted");
}

// ---------------- Navigation / edit ----------------

static void editor_move_cursor_utf8(int key) {
  Line *l = curline();
  if (!l) return;

  switch (key) {
    case KEY_LEFT:
      if (E.cx > 0) E.cx = utf8_prev_start(l->s, E.cx);
      else if (E.cy > 0) { E.cy--; l=curline(); E.cx = l ? l->len : 0; }
      break;

    case KEY_RIGHT:
      if (E.cx < l->len) {
        size_t step = utf8_len_at(l->s + E.cx);
        if (E.cx + step > l->len) step = 1;
        E.cx += step;
      } else if (E.cy + 1 < E.buf.n) { E.cy++; E.cx=0; }
      break;

    case KEY_UP:
      if (E.cy > 0) E.cy--;
      break;

    case KEY_DOWN:
      if (E.cy + 1 < E.buf.n) E.cy++;
      break;
  }

  clamp_cursor();
  selection_update_end();
}

static void editor_line_home(void) { E.cx=0; clamp_cursor(); selection_update_end(); speak_text("begin of line"); }
static void editor_line_end(void)  { Line *l=curline(); if (l) E.cx=l->len; clamp_cursor(); selection_update_end(); speak_text("end of line"); }
static void editor_file_top(void)  { E.cy=0; E.cx=0; clamp_cursor(); selection_update_end(); speak_text("begin of file"); }
static void editor_file_bottom(void) {
  if (E.buf.n==0) { E.cy=E.cx=0; speak_text("end of file"); return; }
  E.cy = E.buf.n-1;
  Line *l=curline();
  E.cx = l ? l->len : 0;
  clamp_cursor(); selection_update_end();
  speak_text("end of file");
}

static void editor_word_left(void) {
  while (1) {
    Line *l=curline(); if (!l) return;
    if (E.cx==0) {
      if (E.cy==0) break;
      E.cy--; l=curline(); E.cx = l? l->len : 0;
      continue;
    }
    while (E.cx>0 && isspace((unsigned char)l->s[E.cx-1])) E.cx--;
    while (E.cx>0 && is_word_char((unsigned char)l->s[E.cx-1])) E.cx--;

    // jnc
    while (E.cx>0 && !is_word_char((unsigned char)l->s[E.cx])) E.cx--;
    // if (E.cx<l->len) break;
    break;
  }
  clamp_cursor(); selection_update_end();
  speak_text("word left");
}

static void editor_word_right(void) {
  while (1) {
    Line *l=curline(); if (!l) return;
    if (E.cx >= l->len) {
      if (E.cy+1 >= E.buf.n) break;
      E.cy++; E.cx=0;
      continue;
    }
    if (is_word_char((unsigned char)l->s[E.cx])) {
      while (E.cx<l->len && is_word_char((unsigned char)l->s[E.cx])) E.cx++;
    }
    while (E.cx<l->len && !is_word_char((unsigned char)l->s[E.cx])) E.cx++;
    if (E.cx<l->len) break;
  }
  clamp_cursor(); selection_update_end();
  speak_text("word right");
}

static void insert_text_recorded(const char *text) {
  if (!text) return;
  if (selection_has_text()) {
    Pos a,b; selection_normalized(&a,&b);
    replace_range_with_text_group(a,b,text);
    return;
  }
  Pos start=(Pos){E.cy,E.cx};
  E.suppress_record=true;
  editor_insert_string_no_record(text);
  E.suppress_record=false;
  record_action(make_insert_action(start, text));
}

static void backspace_recorded(void) {
  if (selection_has_text()) {
    Pos a,b; selection_normalized(&a,&b);
    delete_range_recorded(a,b);
    E.have_selection=false; E.selecting=false;
    return;
  }
  if (E.cy==0 && E.cx==0) return;

  Pos a,b;
  Line *l=curline();
  if (!l) return;

  if (E.cx > 0) { a=(Pos){E.cy, utf8_prev_start(l->s, E.cx)}; b=(Pos){E.cy,E.cx}; }
  else {
    Line *prev = &E.buf.lines[E.cy-1];
    a=(Pos){E.cy-1, prev->len};
    b=(Pos){E.cy, 0};
  }
  delete_range_recorded(a,b);
}

static void delete_forward_recorded(void) {
  if (selection_has_text()) {
    Pos a,b; selection_normalized(&a,&b);
    delete_range_recorded(a,b);
    E.have_selection=false; E.selecting=false;
    return;
  }
  Line *l=curline(); if (!l) return;
  if (E.cx==l->len && E.cy+1>=E.buf.n) return;

  Pos a=(Pos){E.cy,E.cx};
  Pos b;
  if (E.cx < l->len) {
    size_t step = utf8_len_at(l->s + E.cx);
    if (E.cx + step > l->len) step = 1;
    b=(Pos){E.cy, E.cx + step};
  } else {
    b=(Pos){E.cy+1,0};
  }
  delete_range_recorded(a,b);
}

// ---------------- Help/toggles/file prompts ----------------

static void toggle_speech(void) {
  pthread_mutex_lock(&SP.mu);
  SP.enabled = !SP.enabled;
  bool on = SP.enabled;
  pthread_mutex_unlock(&SP.mu);
  set_status("Speech %s", on ? "on" : "off");
  if (on) speak_text("speech on");
}

static void toggle_echo_mode(void) {
  E.echo_mode = (E.echo_mode==ECHO_CHAR)? ECHO_WORD : ECHO_CHAR;
  if (E.echo_mode==ECHO_CHAR) { set_status("Echo: character"); speak_text("character mode"); }
  else { set_status("Echo: word"); speak_text("word mode"); }
}

static void speak_cursor_pos(void) {
  speak_text("line %zu column %zu", E.cy+1, E.cx+1);
  set_status("Line %zu Col %zu", E.cy+1, E.cx+1);
}

static char *prompt_input(const char *prompt, const char *def) {
  size_t cap=256, len=0;
  char *buf=(char*)malloc(cap);
  if (!buf) return NULL;
  buf[0]='\0';

  while (!g_exit_requested) {
    if (def && def[0] && len==0) set_status("%s[%s] ", prompt, def);
    else set_status("%s%s", prompt, buf);

    int c=getch();
    if (c==ERR) continue;

    if (c==27) { free(buf); set_status("Canceled"); speak_text("canceled"); return NULL; }
    if (c=='\n' || c=='\r') {
      if (len==0 && def && def[0]) { free(buf); return strdup(def); }
      if (len==0) { free(buf); return NULL; }
      return buf;
    }
    if (c==KEY_BACKSPACE || c==127) {
      if (len>0) { buf[--len]='\0'; speak_char("backspace"); }
      continue;
    }
    if (isprint(c) || c=='\t') {
      if (len+2 >= cap) { cap*=2; char *nb=(char*)realloc(buf,cap); if(!nb){free(buf);return NULL;} buf=nb; }
      buf[len++] = (char)c;
      buf[len]='\0';
      speak_typed_ascii(c);
    }
  }

  free(buf);
  return NULL;
}

static void editor_open_file(const char *path) {
  FILE *fp=fopen(path,"r");
  if (!fp) { set_status("Open failed: %s", strerror(errno)); speak_text("open failed"); return; }

  buffer_free(&E.buf);
  buffer_init(&E.buf);

  char *line=NULL; size_t cap=0; ssize_t n;
  while ((n=getline(&line,&cap,fp)) != -1) {
    while (n>0 && (line[n-1]=='\n' || line[n-1]=='\r')) line[--n]='\0';
    Line l; line_init(&l);
    line_append(&l, line, (size_t)n);
    buffer_insert_line(&E.buf, E.buf.n, l);
  }
  free(line);
  fclose(fp);

  if (E.buf.n==0) { Line l; line_init(&l); buffer_insert_line(&E.buf,0,l); }

  free(E.filename);
  E.filename=strdup(path);

  E.cx=E.cy=0;
  E.rowoff=E.coloff=0;
  E.dirty=false; E.quit_confirm=0;
  E.have_selection=false; E.selecting=false;

  stack_clear(&E.undo); stack_clear(&E.redo);
  stack_init(&E.undo); stack_init(&E.redo);

  set_status("Opened %s", path);
  speak_text("opened");
}

static void editor_save_to(const char *path) {
  FILE *fp=fopen(path,"w");
  if (!fp) { set_status("Save failed: %s", strerror(errno)); speak_text("save failed"); return; }

  for (size_t i=0;i<E.buf.n;i++) {
    fwrite(E.buf.lines[i].s, 1, E.buf.lines[i].len, fp);
    fputc('\n', fp);
  }
  fclose(fp);

  E.dirty=false;
  set_status("Saved %s", path);
  speak_text("saved");
}

static void do_open_prompt(void) {
  speak_text("open");
  char *name = prompt_input("Open: ", NULL);
  if (!name) return;
  editor_open_file(name);
  free(name);
}

static void do_save_prompt(void) {
  speak_text("save");
  char *name = prompt_input("Save as: ", E.filename);
  if (!name) return;
  free(E.filename);
  E.filename = strdup(name);
  editor_save_to(E.filename);
  free(name);
}

static void speak_word_at_cursor_cmd(void) {
  Line *l = curline();
  char *w = word_at_cursor(l, E.cx);
  if (!w || !w[0]) { free(w); speak_text("no word"); set_status("No word at cursor"); return; }
  speak_text("%s", w);
  set_status("Word: %s", w);
  free(w);
}

static const char *HELP_LINES[] = {
  "Ctrl+Q Quit (twice if modified)",
  "Ctrl+H Help (this screen)",
  "Ctrl+P Speak cursor position (line/column)",
  "Ctrl+D Speak word at cursor",
  "Ctrl+O Open",
  "Ctrl+S Save As",
  "Ctrl+Z Undo",
  "Ctrl+U Redo",
  "Ctrl+E Speech on/off",
  "Ctrl+T Toggle echo: last character / last word",
  "Ctrl+Y Stop speech now",
  "Ctrl+L Speak current line (punctuation expanded)",
  "Ctrl+R Speak entire buffer (punctuation expanded)",
  "Ctrl+G Top of file",
  "Alt+J Bottom of file",
  "F6 Bottom of file",
  "Home or Ctrl+A Start of line",
  "End  or Ctrl+N End of line",
  "Ctrl+B Word back",
  "Ctrl+F Word forward",
  "Ctrl+K Selection start/end/clear",
  "F2 Select all",
  "Ctrl+W Copy selection (speaks copied text)",
  "Ctrl+X Cut selection (speaks cut text)",
  "Ctrl+V Paste",
  "Ctrl+/  Find text",
  "Ctrl+]  Find next",
  "Ctrl+\\ Find previous",
  "Esc to exit from search mode, open and save mode.",
  "Arrow keys: move and speak character under cursor",
  NULL
};

static void show_help(void) {
  clear();
  int row=0;
  mvaddstr(row++,0,"Pina Editor Help / Keybindings");
  mvaddstr(row++,0,"Press any key to return.");
  row++;

  for (int i=0; HELP_LINES[i]; i++) mvaddnstr(row++, 0, HELP_LINES[i], COLS-1);
  refresh();

  speak_text("help. key bindings.");
  for (int i=0; HELP_LINES[i]; i++) speak_text("%s", HELP_LINES[i]);

  timeout(-1);
  (void)getch();
  timeout(50);

  set_status("Back to editor");
  speak_text("back to editor");
}

// ---------------- UI drawing (with line numbers + selection highlight) ----------------

static void editor_scroll(void) {
  int g = gutter_width();
  int textcols = E.screencols - g;
  if (textcols < 1) textcols = 1;
  int textrows = E.screenrows - 2;

  if ((int)E.cy < (int)E.rowoff) E.rowoff = E.cy;
  if ((int)E.cy >= (int)(E.rowoff + (size_t)textrows))
    E.rowoff = E.cy - (size_t)textrows + 1;

  Line *l = curline();
  size_t curcol = line_col_from_byte(l, E.cx);

  if ((int)curcol < (int)E.coloff) E.coloff = curcol;
  if ((int)curcol >= (int)(E.coloff + (size_t)textcols))
    E.coloff = curcol - (size_t)textcols + 1;
}


// Forward for search highlight (added in section 4)
static bool is_search_match(size_t y, size_t x);

static void draw_rows(void) {
  int g = gutter_width();
  int textcols = E.screencols - g;
  if (textcols < 1) textcols = 1;
  int textrows = E.screenrows - 2;

  for (int y = 0; y < textrows; y++) {
    size_t filerow = E.rowoff + (size_t)y;
    move(y, 0);
    clrtoeol();

    if (filerow >= E.buf.n) {
      for (int i = 0; i < g - 1 && i < E.screencols; i++) mvaddch(y, i, ' ');
      if (g - 1 < E.screencols) mvaddch(y, g - 1, '~');
      continue;
    }

    char ln[32];
    int gw = g;
    if (gw > (int)sizeof(ln) - 2) gw = (int)sizeof(ln) - 2;
    snprintf(ln, sizeof(ln), "%*zu ", gw - 1, filerow + 1);
    mvaddnstr(y, 0, ln, g);

    Line *l = &E.buf.lines[filerow];

    size_t start_byte = line_byte_from_col(l, E.coloff);
    size_t byte = start_byte;

    size_t abs_col = E.coloff;       // absolute display column in file line
    int drawn_cols = 0;

    move(y, g);

    while (byte < l->len && drawn_cols < textcols) {
      uint32_t cp = 0;
      size_t n = utf8_next((const unsigned char*)l->s + byte, &cp);

      attr_t attr = A_NORMAL;
      if (is_selected(filerow, byte)) attr |= A_STANDOUT;
      if (is_search_match(filerow, byte)) attr |= A_UNDERLINE;

      if (cp == '\t') {
        int w = cp_display_width(cp, (int)abs_col);
        for (int k = 0; k < w && drawn_cols < textcols; k++) {
          add_wchar_attr(L' ', attr);
          drawn_cols++;
          abs_col++;
        }
        byte += n;
        continue;
      }

      wchar_t wc = (wchar_t)cp;
      int w = cp_display_width(cp, (int)abs_col);
      if (drawn_cols + w > textcols) break;

      add_wchar_attr(wc, attr);
      drawn_cols += w;
      abs_col += (size_t)w;
      byte += n;
    }
  }
}


static void draw_status_bar(void) {
  attron(A_REVERSE);
  char left[256], right[256];
  const char *fn = E.filename ? E.filename : "[No Name]";
  const char *echo = (E.echo_mode==ECHO_CHAR)? "char" : "word";
  snprintf(left,sizeof(left)," %s%s ", fn, E.dirty?" (modified)":"");
  snprintf(right,sizeof(right),"Ln %zu Col %zu Speech:%s Echo:%s ",
           E.cy+1, E.cx+1, SP.enabled?"on":"off", echo);

  int y=E.screenrows-2;
  mvaddnstr(y,0,left,E.screencols);
  int rlen=(int)strlen(right);
  if (rlen < E.screencols) mvaddnstr(y, E.screencols-rlen, right, rlen);

  int llen=(int)strlen(left);
  for (int i=llen; i<E.screencols-rlen; i++) mvaddch(y,i,' ');
  attroff(A_REVERSE);
}

static void draw_message_bar(void) {
  int y=E.screenrows-1;
  move(y,0);
  clrtoeol();
  mvaddnstr(y,0,E.status,E.screencols);
}

static void editor_refresh_screen(void) {
  getmaxyx(stdscr, E.screenrows, E.screencols);
  editor_scroll();

  erase();
  draw_rows();
  draw_status_bar();
  draw_message_bar();

  int g = gutter_width();
  int cy = (int)E.cy - (int)E.rowoff;
  Line *l = curline();
  size_t curcol = line_col_from_byte(l, E.cx);
  int cx = (int)curcol - (int)E.coloff + g;

  if (cy < 0) cy = 0;
  if (cx < g) cx = g;
  move(cy, cx);


  refresh();
}

// ---------------- Speak buffer ----------------

static void speak_buffer_expanded(void) {
  speak_text("buffer");
  for (size_t i=0;i<E.buf.n;i++) speak_line_expanded(&E.buf.lines[i]);
}

// ---------------- Main input ----------------

static void editor_process_keypress(void) {
  KeyEv ev;
  if (!read_keyev(&ev)) return;
  int c = ev.key;


  if (c == CTRL_KEY('y')) { set_status("Speech stopped"); speech_stop_now(); return; }
  if (c == CTRL_KEY('h')) { show_help(); return; }

  // Arrow keys: move THEN speak char at cursor
  if (c == KEY_LEFT || c == KEY_RIGHT || c == KEY_UP || c == KEY_DOWN) {
    arrow_move_and_speak(c);
    return;
  }


  if (c == KEY_HOME) { editor_line_home(); return; }
  if (c == KEY_END)  { editor_line_end();  return; }

  if (c == KEY_DC) { speak_char("delete"); delete_forward_recorded(); return; }

  // Enter: KEY_ENTER or '\r' inserts newline.
  // Ctrl+J (LF, '\n') is reserved for Bottom-of-file.
  if ((ev.is_key && c == KEY_ENTER) || (!ev.is_key && ev.ch == L'\r')) {
    if (E.echo_mode == ECHO_WORD) {
      Line *l = curline();
      char *w = word_before_cursor(l, E.cx);
      if (w && w[0]) speak_text("%s", w);
      free(w);
    }
    speak_char("enter");
    insert_text_recorded("\n");
    E.quit_confirm = 0;
    return;
  }

  // Alt+J (ESC then 'j') => Bottom of file (doesn't collide with Enter)
  if (!ev.is_key && ev.ch == 27) { // ESC
    int old_to = 50;
    wtimeout(stdscr, 0);          // peek immediately
    KeyEv ev2;
    bool got = read_keyev(&ev2);
    wtimeout(stdscr, old_to);     // restore

    if (got && !ev2.is_key && (ev2.ch == L'j' || ev2.ch == L'J')) {
      editor_file_bottom();
      E.quit_confirm = 0;
      return;
    }
    // If ESC alone, ignore (or you can speak "escape")
  }

  // Optional: F6 => Bottom of file (nice fallback)
  if (ev.is_key && c == KEY_F(6)) {
    editor_file_bottom();
    E.quit_confirm = 0;
    return;
  }

  // Enter: accept both LF and CR as "new line"
  if ((ev.is_key && c == KEY_ENTER) || (!ev.is_key && (ev.ch == L'\n' || ev.ch == L'\r'))) {
    if (E.echo_mode == ECHO_WORD) {
      Line *l = curline();
      char *w = word_before_cursor(l, E.cx);
      if (w && w[0]) speak_text("%s", w);
      free(w);
    }
    speak_char("enter");
    insert_text_recorded("\n");
    E.quit_confirm = 0;
    return;
  }



  if (is_backspace_key(c)) { speak_char("backspace"); backspace_recorded(); return; }

  if (c == '\t') { speak_char("tab"); insert_text_recorded("\t"); return; }

  if (ev.is_key && c == KEY_F(2)) {
    selection_select_all();
    E.quit_confirm = 0;
    return;
  }

  switch (c) {
    case CTRL_KEY('q'):
      if (E.dirty && E.quit_confirm==0) {
        E.quit_confirm=1;
        set_status("Unsaved! Press Ctrl+Q again to quit.");
        speak_text("unsaved changes. press control q again to quit");
        return;
      }
      g_exit_requested=1;
      return;

    case CTRL_KEY('_'): do_find_prompt(); E.quit_confirm=0; return;   // Ctrl+/ on most keyboards
    case CTRL_KEY(']'): editor_find_next(true); E.quit_confirm=0; return;  // next
    case CTRL_KEY('\\'): editor_find_next(false); E.quit_confirm=0; return; // previous


    case CTRL_KEY('o'): do_open_prompt(); E.quit_confirm=0; return;
    case CTRL_KEY('s'): do_save_prompt(); E.quit_confirm=0; return;

    case CTRL_KEY('z'): do_undo(); E.quit_confirm=0; return;
    case CTRL_KEY('u'): do_redo(); E.quit_confirm=0; return;

    case CTRL_KEY('e'): toggle_speech(); E.quit_confirm=0; return;
    case CTRL_KEY('t'): toggle_echo_mode(); E.quit_confirm=0; return;

    case CTRL_KEY('p'): speak_cursor_pos(); E.quit_confirm=0; return;

    case CTRL_KEY('d'): speak_word_at_cursor_cmd(); E.quit_confirm=0; return;

    case CTRL_KEY('l'):
      speak_text("line");
      speak_line_expanded(curline());
      E.quit_confirm=0;
      return;

    case CTRL_KEY('r'):
      speak_buffer_expanded();
      E.quit_confirm=0;
      return;

    case CTRL_KEY('g'): editor_file_top(); E.quit_confirm=0; return;
    case CTRL_KEY('j'): editor_file_bottom(); E.quit_confirm=0; return;

    case CTRL_KEY('a'): editor_line_home(); E.quit_confirm=0; return;
    case CTRL_KEY('n'): editor_line_end();  E.quit_confirm=0; return;

    case CTRL_KEY('b'): editor_word_left();  E.quit_confirm=0; return;
    case CTRL_KEY('f'): editor_word_right(); E.quit_confirm=0; return;

    // Selection key changed here:
    case CTRL_KEY('k'): selection_toggle(); E.quit_confirm=0; return;

    case CTRL_KEY('w'): copy_or_cut(false); E.quit_confirm=0; return;
    case CTRL_KEY('x'): copy_or_cut(true);  E.quit_confirm=0; return;
    case CTRL_KEY('v'): paste_clipboard();  E.quit_confirm=0; return;

    default: break;
  }

  // Printable characters (ASCII or Unicode)
  if (!ev.is_key) {
    wchar_t wc = ev.ch;

    // Tab insertion
    if (wc == L'\t') { speak_char("tab"); insert_text_recorded("\t"); E.quit_confirm=0; return; }

    // Backspace as control char
    if (wc == 127 || wc == 8) { speak_char("backspace"); backspace_recorded(); E.quit_confirm=0; return; }

    if (iswprint((wint_t)wc)) {
      if (E.echo_mode == ECHO_CHAR) {
        speak_typed_wchar(wc);
      } else {
        // Word mode: speak previous word when a delimiter is typed
        bool is_delim = iswspace((wint_t)wc) || (!iswalnum((wint_t)wc) && wc != L'_');
        if (is_delim) {
          Line *l = curline();
          char *w = word_before_cursor(l, E.cx);
          if (w && w[0]) speak_text("%s", w);
          free(w);
          speak_typed_wchar(wc);
        }
      }
      insert_wchar_recorded(wc);
      E.quit_confirm = 0;
      return;
    }
  }

}

// ---------------- Init / cleanup ----------------

static void editor_new_empty(void) {
  buffer_init(&E.buf);
  Line l; line_init(&l);
  buffer_insert_line(&E.buf, 0, l);

  E.cx=E.cy=0;
  E.rowoff=E.coloff=0;
  E.dirty=false;
  E.quit_confirm=0;

  E.selecting=false;
  E.have_selection=false;
  E.echo_mode=ECHO_CHAR;

  stack_init(&E.undo);
  stack_init(&E.redo);
  E.in_undo_redo=false;
  E.suppress_record=false;

  E.filename=NULL;

  E.find_query = NULL;
  E.have_match = false;
  E.match_len = 0;
}

static void cleanup(void) {
  if (isendwin() == FALSE) endwin();
  free(E.find_query);
  buffer_free(&E.buf);
  free(E.filename);
  free(g_clipboard);
  stack_clear(&E.undo);
  stack_clear(&E.redo);
  restore_termios();
}

int main(int argc, char **argv) {
  setlocale(LC_ALL, "");

  const char *voice="en";
  const char *file=NULL;
  for (int i=1;i<argc;i++) {
    if (!strcmp(argv[i], "-v") && i+1<argc) voice = argv[++i];
    else file = argv[i];
  }

  signal(SIGPIPE, SIG_IGN);

  save_termios();
  atexit(cleanup);

  struct sigaction sa;
  memset(&sa,0,sizeof(sa));
  sa.sa_handler=on_signal;
  sigaction(SIGINT,&sa,NULL);
  sigaction(SIGTERM,&sa,NULL);
  sigaction(SIGHUP,&sa,NULL);
  sigaction(SIGQUIT,&sa,NULL);

  speech_init(voice);

  initscr();
  raw();
  noecho();
  keypad(stdscr, TRUE);
  curs_set(1);
  timeout(50);

  make_ctrl_keys_reliable();

  memset(&E,0,sizeof(E));
  editor_new_empty();

  set_status("Ctrl+H help | Ctrl+K select | Ctrl+W copy | Ctrl+X cut | Ctrl+V paste | Ctrl+D speak word | Ctrl+Y stop speech");
  speak_text("Pina Editor ready");

  if (file) editor_open_file(file);

  while (!g_exit_requested) {
    editor_refresh_screen();
    editor_process_keypress();
  }

  speech_shutdown();
  return 0;
}
