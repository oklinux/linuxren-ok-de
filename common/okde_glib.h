#ifndef OKDE_GLIB_H
#define OKDE_GLIB_H

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int gboolean;
typedef int gint;
typedef unsigned int guint;
typedef unsigned long gsize;
typedef unsigned char guchar;
typedef void *gpointer;
typedef const void *gconstpointer;
typedef ssize_t gssize;
typedef int GPid;
typedef void (*GDestroyNotify)(gpointer);
typedef gpointer (*GThreadFunc)(gpointer);
typedef guint (*GHashFunc)(gconstpointer);
typedef gboolean (*GEqualFunc)(gconstpointer, gconstpointer);
typedef gint (*GCompareFunc)(gconstpointer, gconstpointer);

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

#define G_FILE_TEST_IS_REGULAR  (1 << 0)
#define G_FILE_TEST_IS_DIR      (1 << 1)
#define G_FILE_TEST_IS_SYMLINK  (1 << 2)
#define G_FILE_TEST_IS_EXECUTABLE (1 << 3)
#define G_FILE_TEST_EXISTS      (1 << 4)

#define G_N_ELEMENTS(arr) (sizeof(arr) / sizeof((arr)[0]))
#define G_FILE_COPY_OVERWRITE 1
#define G_SPAWN_SEARCH_PATH 1
#define G_FILE_ERROR 0

typedef struct stat GStatBuf;

typedef struct GError {
    gint code;
    char *message;
} GError;

typedef struct GString {
    char *str;
    size_t len;
    size_t alloc;
} GString;

typedef struct GArray {
    char *data;
    guint len;
    guint cap;
    guint elem_size;
    gboolean zero_terminated;
    GDestroyNotify clear_func;
} GArray;

typedef struct GPtrArray {
    gpointer *pdata;
    guint len;
    guint cap;
    GDestroyNotify free_func;
    gboolean null_terminated;
} GPtrArray;

typedef struct GHashTable {
    struct GHashNode *head;
    GHashFunc hash;
    GEqualFunc equal;
    GDestroyNotify key_destroy;
    GDestroyNotify value_destroy;
} GHashTable;

typedef struct GDir {
    DIR *dir;
} GDir;

typedef struct GDateTime {
    time_t t;
    struct tm tm;
} GDateTime;

typedef struct GFile {
    char *path;
} GFile;

typedef struct GThread {
    pthread_t thread;
} GThread;

void *g_malloc(size_t n);
void *g_malloc0(size_t n);
void *g_realloc(void *p, size_t n);
void g_free(void *p);
char *g_strdup(const char *s);
char *g_strndup(const char *s, size_t n);
char *g_strdup_printf(const char *fmt, ...) __attribute__((format(printf,1,2)));
gsize g_strlcpy(char *dst, const char *src, size_t size);
char *g_strstrip(char *s);
char **g_strsplit(const char *str, const char *delim, int max_tokens);
void g_strfreev(char **strv);
guint g_strv_length(char **strv);
int g_ascii_strcasecmp(const char *a, const char *b);
guint g_str_hash(gconstpointer p);
gboolean g_str_equal(gconstpointer a, gconstpointer b);
gboolean g_str_has_prefix(const char *s, const char *prefix);
gboolean g_str_has_suffix(const char *s, const char *suffix);
const char *g_strerror(int errnum);
int g_utf8_collate(const char *a, const char *b);
void g_usleep(unsigned long usec);

char *g_build_filename(const char *first, ...) __attribute__((sentinel));
char *g_path_get_dirname(const char *path);
char *g_path_get_basename(const char *path);
char *g_canonicalize_filename(const char *path, const char *relative_to);
int g_mkdir_with_parents(const char *path, int mode);
int g_lstat(const char *path, GStatBuf *st);
int g_chmod(const char *path, int mode);
int g_unlink(const char *path);
int g_rmdir(const char *path);
gboolean g_file_test(const char *path, int test);

const char *g_getenv(const char *name);
int g_setenv(const char *name, const char *value, int overwrite);
const char *g_get_home_dir(void);
const char *g_get_user_config_dir(void);
const char *g_get_user_data_dir(void);
const char *const *g_get_system_data_dirs(void);

gboolean g_file_get_contents(const char *path, char **contents, gsize *length, GError **err);
gboolean g_file_set_contents(const char *path, const char *contents, gssize length, GError **err);
GFile *g_file_new_for_path(const char *path);
void g_object_unref(gpointer obj);
gboolean g_file_copy(GFile *src, GFile *dst, int flags, void *progress_cb, void *progress_data, void *cancellable, GError **err);

GDir *g_dir_open(const char *path, guint flags, GError **err);
const char *g_dir_read_name(GDir *dir);
void g_dir_close(GDir *dir);

GString *g_string_new(const char *init);
GString *g_string_append(GString *s, const char *val);
GString *g_string_append_c(GString *s, char c);
char *g_string_free(GString *s, gboolean free_segment);

GArray *g_array_new(gboolean zero_terminated, gboolean clear, guint element_size);
void g_array_append_vals(GArray *a, gconstpointer data, guint len);
void g_array_unref(GArray *a);
#define g_array_append_val(a, v) do { __typeof__(v) _okde_v = (v); g_array_append_vals((a), &_okde_v, 1); } while (0)
#define g_array_index(a, t, i) (((t *)((a)->data))[(i)])

GPtrArray *g_ptr_array_new_with_free_func(GDestroyNotify free_func);
void g_ptr_array_add(GPtrArray *a, gpointer data);
void g_ptr_array_sort(GPtrArray *a, GCompareFunc cmp);
void g_ptr_array_unref(GPtrArray *a);
#define g_ptr_array_index(a, i) ((a)->pdata[(i)])

GHashTable *g_hash_table_new_full(GHashFunc hash, GEqualFunc equal, GDestroyNotify key_destroy, GDestroyNotify value_destroy);
void g_hash_table_replace(GHashTable *ht, gpointer key, gpointer value);
gboolean g_hash_table_add(GHashTable *ht, gpointer key);
gpointer g_hash_table_lookup(GHashTable *ht, gconstpointer key);
gboolean g_hash_table_contains(GHashTable *ht, gconstpointer key);
void g_hash_table_destroy(GHashTable *ht);

GDateTime *g_date_time_new_now_local(void);
char *g_date_time_format(GDateTime *dt, const char *format);
void g_date_time_unref(GDateTime *dt);

guchar *g_base64_decode(const char *text, gsize *out_len);
char *g_base64_encode(const guchar *data, gsize len);

gboolean g_shell_parse_argv(const char *command_line, gint *argcp, char ***argvp, GError **err);
gboolean g_spawn_async(const char *working_dir, char **argv, char **envp, int flags,
                       void *child_setup, void *user_data, GPid *child_pid, GError **err);
GThread *g_thread_new(const char *name, GThreadFunc func, gpointer data);
void g_thread_unref(GThread *thread);

void g_set_error(GError **err, int domain, int code, const char *format, ...) __attribute__((format(printf,4,5)));
void g_error_free(GError *err);
int g_file_error_from_errno(int errnum);

#define g_new(type, n) ((type *)g_malloc(sizeof(type) * (size_t)(n)))
#define g_new0(type, n) ((type *)g_malloc0(sizeof(type) * (size_t)(n)))

#ifdef __cplusplus
}
#endif

#endif
