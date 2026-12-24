#ifndef OKDE_JSON_H
#define OKDE_JSON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct json_object json_object;

enum json_type {
    json_type_null = 0,
    json_type_boolean,
    json_type_double,
    json_type_int,
    json_type_object,
    json_type_array,
    json_type_string
};

#define JSON_C_TO_STRING_PLAIN 0
#define JSON_C_TO_STRING_SPACED 1
#define JSON_C_TO_STRING_PRETTY 2

json_object *json_object_new_null(void);
json_object *json_object_new_object(void);
json_object *json_object_new_array(void);
json_object *json_object_new_string(const char *s);
json_object *json_object_new_string_len(const char *s, int len);
json_object *json_object_new_int(int v);
json_object *json_object_new_int64(int64_t v);
json_object *json_object_new_boolean(int v);
json_object *json_object_new_double(double v);

json_object *json_object_get(json_object *obj);
void json_object_put(json_object *obj);

enum json_type json_object_get_type(const json_object *obj);
int json_object_is_type(const json_object *obj, enum json_type type);
const char *json_object_get_string(json_object *obj);
int json_object_get_string_len(json_object *obj);
int json_object_get_int(json_object *obj);
int64_t json_object_get_int64(json_object *obj);
int json_object_get_boolean(json_object *obj);
double json_object_get_double(json_object *obj);

int json_object_object_add(json_object *obj, const char *key, json_object *val);
int json_object_object_get_ex(const json_object *obj, const char *key, json_object **val);
size_t json_object_object_length(const json_object *obj);
const char *json_object_object_get_at(json_object *obj, size_t index, json_object **val);

int json_object_array_add(json_object *obj, json_object *val);
size_t json_object_array_length(const json_object *obj);
json_object *json_object_array_get_idx(const json_object *obj, size_t index);

const char *json_object_to_json_string_ext(json_object *obj, int flags);
json_object *json_tokener_parse(const char *text);

#ifdef __cplusplus
}
#endif

#endif
