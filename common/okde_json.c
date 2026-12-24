#define _GNU_SOURCE
#include "okde_json.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

typedef struct json_kv {
    char *key;
    json_object *val;
    struct json_kv *next;
} json_kv;

struct json_object {
    int refcount;
    enum json_type type;
    union {
        int boolean;
        int64_t i64;
        double dbl;
        char *str;
        struct { json_kv *head, *tail; size_t len; } obj;
        struct { json_object **items; size_t len, cap; } arr;
    } u;
};

static json_object *node_new(enum json_type t)
{
    json_object *j = calloc(1, sizeof(*j));
    if (j) { j->refcount = 1; j->type = t; }
    return j;
}

json_object *json_object_new_null(void) { return node_new(json_type_null); }
json_object *json_object_new_object(void) { return node_new(json_type_object); }
json_object *json_object_new_array(void) { return node_new(json_type_array); }
json_object *json_object_new_string(const char *s)
{
    json_object *j = node_new(json_type_string);
    if (j) j->u.str = strdup(s ? s : "");
    return j;
}
json_object *json_object_new_string_len(const char *s, int len)
{
    json_object *j = node_new(json_type_string);
    if (j) {
        size_t n = len > 0 && s ? (size_t)len : 0;
        j->u.str = malloc(n + 1);
        if (!j->u.str) { free(j); return NULL; }
        if (n) memcpy(j->u.str, s, n);
        j->u.str[n] = '\0';
    }
    return j;
}
json_object *json_object_new_int(int v)
{
    json_object *j = node_new(json_type_int);
    if (j) j->u.i64 = v;
    return j;
}
json_object *json_object_new_int64(int64_t v)
{
    json_object *j = node_new(json_type_int);
    if (j) j->u.i64 = v;
    return j;
}
json_object *json_object_new_boolean(int v)
{
    json_object *j = node_new(json_type_boolean);
    if (j) j->u.boolean = v ? 1 : 0;
    return j;
}
json_object *json_object_new_double(double v)
{
    json_object *j = node_new(json_type_double);
    if (j) j->u.dbl = v;
    return j;
}

json_object *json_object_get(json_object *obj)
{
    if (obj) obj->refcount++;
    return obj;
}

void json_object_put(json_object *obj)
{
    if (!obj) return;
    if (--obj->refcount > 0) return;
    switch (obj->type) {
    case json_type_string:
        free(obj->u.str);
        break;
    case json_type_object: {
        json_kv *kv = obj->u.obj.head;
        while (kv) {
            json_kv *n = kv->next;
            free(kv->key);
            json_object_put(kv->val);
            free(kv);
            kv = n;
        }
        break;
    }
    case json_type_array:
        for (size_t i = 0; i < obj->u.arr.len; i++) json_object_put(obj->u.arr.items[i]);
        free(obj->u.arr.items);
        break;
    default:
        break;
    }
    free(obj);
}

enum json_type json_object_get_type(const json_object *obj)
{
    return obj ? obj->type : json_type_null;
}

int json_object_is_type(const json_object *obj, enum json_type type)
{
    if (!obj) return type == json_type_null;
    return obj->type == type;
}

int json_object_get_string_len(json_object *obj)
{
    if (!obj || obj->type != json_type_string || !obj->u.str) return 0;
    return (int)strlen(obj->u.str);
}

const char *json_object_get_string(json_object *obj)
{
    if (!obj) return NULL;
    if (obj->type == json_type_string) return obj->u.str;
    return NULL;
}

int64_t json_object_get_int64(json_object *obj)
{
    if (!obj) return 0;
    switch (obj->type) {
    case json_type_int: return obj->u.i64;
    case json_type_double: return (int64_t)obj->u.dbl;
    case json_type_boolean: return obj->u.boolean;
    default: return 0;
    }
}

int json_object_get_int(json_object *obj)
{
    int64_t v = json_object_get_int64(obj);
    if (v > INT32_MAX) return INT32_MAX;
    if (v < INT32_MIN) return INT32_MIN;
    return (int)v;
}

int json_object_get_boolean(json_object *obj)
{
    if (!obj) return 0;
    switch (obj->type) {
    case json_type_boolean: return obj->u.boolean;
    case json_type_int: return obj->u.i64 != 0;
    case json_type_double: return obj->u.dbl != 0.0;
    case json_type_string: return obj->u.str && obj->u.str[0] != '\0';
    default: return 0;
    }
}

double json_object_get_double(json_object *obj)
{
    if (!obj) return 0.0;
    if (obj->type == json_type_double) return obj->u.dbl;
    if (obj->type == json_type_int) return (double)obj->u.i64;
    if (obj->type == json_type_boolean) return (double)obj->u.boolean;
    return 0.0;
}

int json_object_object_add(json_object *obj, const char *key, json_object *val)
{
    if (!obj || obj->type != json_type_object || !key) {
        if (val) json_object_put(val);
        return -1;
    }
    json_kv *kv;
    for (kv = obj->u.obj.head; kv; kv = kv->next) {
        if (strcmp(kv->key, key) == 0) {
            json_object_put(kv->val);
            kv->val = val;
            return 0;
        }
    }
    kv = calloc(1, sizeof(*kv));
    if (!kv) { if (val) json_object_put(val); return -1; }
    kv->key = strdup(key);
    kv->val = val;
    if (obj->u.obj.tail) obj->u.obj.tail->next = kv;
    else obj->u.obj.head = kv;
    obj->u.obj.tail = kv;
    obj->u.obj.len++;
    return 0;
}

int json_object_object_get_ex(const json_object *obj, const char *key, json_object **val)
{
    if (val) *val = NULL;
    if (!obj || obj->type != json_type_object || !key) return 0;
    for (json_kv *kv = obj->u.obj.head; kv; kv = kv->next) {
        if (strcmp(kv->key, key) == 0) {
            if (val) *val = kv->val;
            return 1;
        }
    }
    return 0;
}

size_t json_object_object_length(const json_object *obj)
{
    return (obj && obj->type == json_type_object) ? obj->u.obj.len : 0;
}

const char *json_object_object_get_at(json_object *obj, size_t index, json_object **val)
{
    if (val) *val = NULL;
    if (!obj || obj->type != json_type_object) return NULL;
    size_t i = 0;
    for (json_kv *kv = obj->u.obj.head; kv; kv = kv->next, i++) {
        if (i == index) {
            if (val) *val = kv->val;
            return kv->key;
        }
    }
    return NULL;
}

int json_object_array_add(json_object *obj, json_object *val)
{
    if (!obj || obj->type != json_type_array) {
        if (val) json_object_put(val);
        return -1;
    }
    if (obj->u.arr.len == obj->u.arr.cap) {
        size_t ncap = obj->u.arr.cap ? obj->u.arr.cap * 2 : 8;
        json_object **n = realloc(obj->u.arr.items, ncap * sizeof(*n));
        if (!n) { if (val) json_object_put(val); return -1; }
        obj->u.arr.items = n;
        obj->u.arr.cap = ncap;
    }
    obj->u.arr.items[obj->u.arr.len++] = val;
    return 0;
}

size_t json_object_array_length(const json_object *obj)
{
    return (obj && obj->type == json_type_array) ? obj->u.arr.len : 0;
}

json_object *json_object_array_get_idx(const json_object *obj, size_t index)
{
    if (!obj || obj->type != json_type_array || index >= obj->u.arr.len) return NULL;
    return obj->u.arr.items[index];
}

typedef struct {
    char *buf;
    size_t len, cap;
    int flags;
    int depth;
} sbuf;

static void sb_reserve(sbuf *b, size_t add)
{
    if (b->len + add + 1 <= b->cap) return;
    size_t ncap = b->cap ? b->cap : 256;
    while (ncap < b->len + add + 1) ncap *= 2;
    char *n = realloc(b->buf, ncap);
    if (!n) return;
    b->buf = n;
    b->cap = ncap;
}

static void sb_putc(sbuf *b, char c)
{
    sb_reserve(b, 1);
    if (!b->buf) return;
    b->buf[b->len++] = c;
    b->buf[b->len] = '\0';
}

static void sb_puts(sbuf *b, const char *s)
{
    size_t n = strlen(s);
    sb_reserve(b, n);
    if (!b->buf) return;
    memcpy(b->buf + b->len, s, n);
    b->len += n;
    b->buf[b->len] = '\0';
}

static void sb_indent(sbuf *b, int n)
{
    sb_putc(b, '\n');
    for (int i = 0; i < n; i++) sb_puts(b, "  ");
}

static void sb_string(sbuf *b, const char *s)
{
    sb_putc(b, '"');
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        switch (*p) {
        case '"': sb_puts(b, "\\\""); break;
        case '\\': sb_puts(b, "\\\\"); break;
        case '\b': sb_puts(b, "\\b"); break;
        case '\f': sb_puts(b, "\\f"); break;
        case '\n': sb_puts(b, "\\n"); break;
        case '\r': sb_puts(b, "\\r"); break;
        case '\t': sb_puts(b, "\\t"); break;
        default:
            if (*p < 0x20) {
                char tmp[8];
                snprintf(tmp, sizeof(tmp), "\\u%04x", *p);
                sb_puts(b, tmp);
            } else {
                sb_putc(b, (char)*p);
            }
            break;
        }
    }
    sb_putc(b, '"');
}

static void ser(sbuf *b, json_object *j)
{
    if (!j) { sb_puts(b, "null"); return; }
    switch (j->type) {
    case json_type_null: sb_puts(b, "null"); break;
    case json_type_boolean: sb_puts(b, j->u.boolean ? "true" : "false"); break;
    case json_type_int: {
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "%lld", (long long)j->u.i64);
        sb_puts(b, tmp);
        break;
    }
    case json_type_double: {
        char tmp[64];
        double v = j->u.dbl;
        if (isnan(v) || isinf(v)) snprintf(tmp, sizeof(tmp), "null");
        else snprintf(tmp, sizeof(tmp), "%.17g", v);
        sb_puts(b, tmp);
        break;
    }
    case json_type_string: sb_string(b, j->u.str); break;
    case json_type_object: {
        sb_putc(b, '{');
        int pretty = (b->flags & JSON_C_TO_STRING_PRETTY) != 0;
        int spaced = (b->flags & JSON_C_TO_STRING_SPACED) != 0;
        b->depth++;
        int first = 1;
        for (json_kv *kv = j->u.obj.head; kv; kv = kv->next) {
            if (!first) sb_putc(b, ',');
            if (pretty) sb_indent(b, b->depth);
            else if (spaced && !first) sb_putc(b, ' ');
            sb_string(b, kv->key);
            sb_putc(b, ':');
            if (pretty || spaced) sb_putc(b, ' ');
            ser(b, kv->val);
            first = 0;
        }
        b->depth--;
        if (pretty && !first) sb_indent(b, b->depth);
        sb_putc(b, '}');
        break;
    }
    case json_type_array: {
        sb_putc(b, '[');
        int pretty = (b->flags & JSON_C_TO_STRING_PRETTY) != 0;
        int spaced = (b->flags & JSON_C_TO_STRING_SPACED) != 0;
        b->depth++;
        for (size_t i = 0; i < j->u.arr.len; i++) {
            if (i) sb_putc(b, ',');
            if (pretty) sb_indent(b, b->depth);
            else if (spaced && i) sb_putc(b, ' ');
            ser(b, j->u.arr.items[i]);
        }
        b->depth--;
        if (pretty && j->u.arr.len) sb_indent(b, b->depth);
        sb_putc(b, ']');
        break;
    }
    }
}

const char *json_object_to_json_string_ext(json_object *obj, int flags)
{
    static __thread sbuf b;
    if (b.buf) b.len = 0;
    b.flags = flags;
    b.depth = 0;
    ser(&b, obj);
    if (!b.buf) return "";
    return b.buf;
}

/* ---------------- parser ---------------- */
typedef struct {
    const char *p;
    int depth;
    int err;
} parser;

static void skip_ws(parser *ps)
{
    while (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r') ps->p++;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_hex4(parser *ps, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hexval(*ps->p++);
        if (h < 0) return 0;
        v = (v << 4) | (unsigned)h;
    }
    *out = v;
    return 1;
}

static void utf8_append(char **buf, size_t *len, size_t *cap, unsigned cp)
{
    if (*len + 5 > *cap) {
        size_t ncap = *cap ? *cap * 2 : 64;
        while (ncap < *len + 5) ncap *= 2;
        char *n = realloc(*buf, ncap);
        if (!n) return;
        *buf = n; *cap = ncap;
    }
    char *b = *buf;
    size_t l = *len;
    if (cp <= 0x7F) b[l++] = (char)cp;
    else if (cp <= 0x7FF) {
        b[l++] = (char)(0xC0 | (cp >> 6));
        b[l++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0xFFFF) {
        b[l++] = (char)(0xE0 | (cp >> 12));
        b[l++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[l++] = (char)(0x80 | (cp & 0x3F));
    } else {
        b[l++] = (char)(0xF0 | (cp >> 18));
        b[l++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        b[l++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[l++] = (char)(0x80 | (cp & 0x3F));
    }
    *len = l;
}

static char *parse_string_raw(parser *ps)
{
    if (*ps->p != '"') { ps->err = 1; return NULL; }
    ps->p++;
    char *buf = NULL;
    size_t len = 0, cap = 0;
    while (*ps->p && *ps->p != '"') {
        unsigned char c = (unsigned char)*ps->p++;
        if (c == '\\') {
            char e = *ps->p++;
            switch (e) {
            case '"': c = '"'; break;
            case '\\': c = '\\'; break;
            case '/': c = '/'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'u': {
                unsigned cp = 0;
                if (!parse_hex4(ps, &cp)) { ps->err = 1; free(buf); return NULL; }
                if (cp >= 0xD800 && cp <= 0xDBFF && ps->p[0] == '\\' && ps->p[1] == 'u') {
                    ps->p += 2;
                    unsigned lo = 0;
                    if (!parse_hex4(ps, &lo)) { ps->err = 1; free(buf); return NULL; }
                    if (lo >= 0xDC00 && lo <= 0xDFFF)
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                utf8_append(&buf, &len, &cap, cp);
                continue;
            }
            default: ps->err = 1; free(buf); return NULL;
            }
        } else if (c < 0x20) {
            ps->err = 1; free(buf); return NULL;
        }
        if (len + 2 > cap) {
            size_t ncap = cap ? cap * 2 : 64;
            char *n = realloc(buf, ncap);
            if (!n) { ps->err = 1; free(buf); return NULL; }
            buf = n; cap = ncap;
        }
        buf[len++] = (char)c;
    }
    if (*ps->p != '"') { ps->err = 1; free(buf); return NULL; }
    ps->p++;
    if (!buf) { buf = malloc(1); if (!buf) { ps->err = 1; return NULL; } }
    buf[len] = '\0';
    return buf;
}

static json_object *parse_value(parser *ps);

static json_object *parse_object(parser *ps)
{
    json_object *obj = json_object_new_object();
    ps->p++;
    skip_ws(ps);
    if (*ps->p == '}') { ps->p++; return obj; }
    for (;;) {
        skip_ws(ps);
        char *key = parse_string_raw(ps);
        if (!key) { json_object_put(obj); return NULL; }
        skip_ws(ps);
        if (*ps->p != ':') { free(key); ps->err = 1; json_object_put(obj); return NULL; }
        ps->p++;
        json_object *val = parse_value(ps);
        if (!val) { free(key); json_object_put(obj); return NULL; }
        json_object_object_add(obj, key, val);
        free(key);
        skip_ws(ps);
        if (*ps->p == ',') { ps->p++; continue; }
        if (*ps->p == '}') { ps->p++; return obj; }
        ps->err = 1;
        json_object_put(obj);
        return NULL;
    }
}

static json_object *parse_array(parser *ps)
{
    json_object *arr = json_object_new_array();
    ps->p++;
    skip_ws(ps);
    if (*ps->p == ']') { ps->p++; return arr; }
    for (;;) {
        json_object *val = parse_value(ps);
        if (!val) { json_object_put(arr); return NULL; }
        json_object_array_add(arr, val);
        skip_ws(ps);
        if (*ps->p == ',') { ps->p++; continue; }
        if (*ps->p == ']') { ps->p++; return arr; }
        ps->err = 1;
        json_object_put(arr);
        return NULL;
    }
}

static json_object *parse_number(parser *ps)
{
    const char *start = ps->p;
    int is_float = 0;
    if (*ps->p == '-') ps->p++;
    while (isdigit((unsigned char)*ps->p)) ps->p++;
    if (*ps->p == '.') {
        is_float = 1; ps->p++;
        while (isdigit((unsigned char)*ps->p)) ps->p++;
    }
    if (*ps->p == 'e' || *ps->p == 'E') {
        is_float = 1; ps->p++;
        if (*ps->p == '+' || *ps->p == '-') ps->p++;
        while (isdigit((unsigned char)*ps->p)) ps->p++;
    }
    char *end = NULL;
    if (is_float) {
        errno = 0;
        double d = strtod(start, &end);
        if (errno == ERANGE || end != ps->p || !isfinite(d)) { ps->err = 1; return NULL; }
        return json_object_new_double(d);
    }
    errno = 0;
    long long v = strtoll(start, &end, 10);
    if (errno == ERANGE || end != ps->p) { ps->err = 1; return NULL; }
    return json_object_new_int64((int64_t)v);
}

static json_object *parse_value(parser *ps)
{
    skip_ws(ps);
    if (ps->depth > 256) { ps->err = 1; return NULL; }
    char c = *ps->p;
    if (c == '{') {
        ps->depth++;
        json_object *o = parse_object(ps);
        ps->depth--;
        return o;
    }
    if (c == '[') {
        ps->depth++;
        json_object *o = parse_array(ps);
        ps->depth--;
        return o;
    }
    if (c == '"') {
        char *s = parse_string_raw(ps);
        if (!s) return NULL;
        json_object *o = json_object_new_string(s);
        free(s);
        return o;
    }
    if (strncmp(ps->p, "true", 4) == 0) { ps->p += 4; return json_object_new_boolean(1); }
    if (strncmp(ps->p, "false", 5) == 0) { ps->p += 5; return json_object_new_boolean(0); }
    if (strncmp(ps->p, "null", 4) == 0) { ps->p += 4; return json_object_new_null(); }
    if (c == '-' || isdigit((unsigned char)c)) return parse_number(ps);
    ps->err = 1;
    return NULL;
}

json_object *json_tokener_parse(const char *text)
{
    if (!text) return NULL;
    parser ps = { .p = text, .depth = 0, .err = 0 };
    json_object *obj = parse_value(&ps);
    if (!obj || ps.err) { if (obj) json_object_put(obj); return NULL; }
    skip_ws(&ps);
    if (*ps.p != '\0') { json_object_put(obj); return NULL; }
    return obj;
}
