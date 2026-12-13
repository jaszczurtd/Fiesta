#include "sc_manifest.h"

#include <jb/array.h>
#include <jb/file.h>
#include <jb/json_tree.h>
#include <jb/json_writer.h>
#include <jb/string.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *sc_manifest_status_str(sc_manifest_status_t status) {
  switch (status) {
  case SC_MANIFEST_OK:
    return "OK";
  case SC_MANIFEST_ERR_NULL_ARG:
    return "NULL_ARG";
  case SC_MANIFEST_ERR_BAD_JSON:
    return "BAD_JSON";
  case SC_MANIFEST_ERR_MISSING_FIELD:
    return "MISSING_FIELD";
  case SC_MANIFEST_ERR_DUPLICATE_FIELD:
    return "DUPLICATE_FIELD";
  case SC_MANIFEST_ERR_FIELD_TOO_LONG:
    return "FIELD_TOO_LONG";
  case SC_MANIFEST_ERR_FIELD_EMPTY:
    return "FIELD_EMPTY";
  case SC_MANIFEST_ERR_BAD_SHA256_FORMAT:
    return "BAD_SHA256_FORMAT";
  case SC_MANIFEST_ERR_BAD_UF2_FILE:
    return "BAD_UF2_FILE";
  case SC_MANIFEST_ERR_UF2_FILE_MISSING:
    return "UF2_FILE_MISSING";
  case SC_MANIFEST_ERR_UNKNOWN_FIELD:
    return "UNKNOWN_FIELD";
  case SC_MANIFEST_ERR_FILE_OPEN:
    return "FILE_OPEN";
  case SC_MANIFEST_ERR_FILE_READ:
    return "FILE_READ";
  case SC_MANIFEST_ERR_FILE_TOO_LARGE:
    return "FILE_TOO_LARGE";
  case SC_MANIFEST_ERR_HASH_BACKEND:
    return "HASH_BACKEND";
  case SC_MANIFEST_ERR_ARTIFACT_HASH_MISMATCH:
    return "ARTIFACT_HASH_MISMATCH";
  case SC_MANIFEST_ERR_MODULE_MISMATCH:
    return "MODULE_MISMATCH";
  case SC_MANIFEST_ERR_SIGNATURE_NOT_SUPPORTED:
    return "SIGNATURE_NOT_SUPPORTED";
  case SC_MANIFEST_ERR_UF2_FILE_MISMATCH:
    return "UF2_FILE_MISMATCH";
  case SC_MANIFEST_ERR_FILE_WRITE:
    return "FILE_WRITE";
  }
  return "UNKNOWN";
}

static const struct {
  const char *name;
  size_t offset, capacity;
} fields[] = {
    {"module_name", offsetof(sc_manifest_t, module_name),
     SC_MANIFEST_MODULE_NAME_MAX},
    {"fw_version", offsetof(sc_manifest_t, fw_version),
     SC_MANIFEST_FW_VERSION_MAX},
    {"build_id", offsetof(sc_manifest_t, build_id), SC_MANIFEST_BUILD_ID_MAX},
    {"sha256", offsetof(sc_manifest_t, sha256_hex), SC_MANIFEST_SHA256_HEX_LEN},
    {"uf2_file", offsetof(sc_manifest_t, uf2_file), SC_MANIFEST_UF2_FILE_MAX},
    {"signature", offsetof(sc_manifest_t, signature),
     SC_MANIFEST_SIGNATURE_MAX},
};
enum { REQUIRED_FIELDS = 4, UF2_FIELD = 4, SIGNATURE_FIELD = 5 };

static const jb_json_limits_t json_parse_limits = {
    SC_MANIFEST_MAX_JSON_SIZE, 16, 1, SC_MANIFEST_MAX_JSON_SIZE, 32, 15, 4096};
static const jb_json_tree_limits_t json_tree_limits = {
    16, 1, SC_MANIFEST_MAX_JSON_SIZE, 4096};

static jb_json_span_t span(const char *text) {
  return (jb_json_span_t){text, strlen(text)};
}

static bool manifest_uf2_file_is_valid(const char *name) {
  return *name && strcmp(name, ".") != 0 && strcmp(name, "..") != 0 &&
         strpbrk(name, "/\\") == NULL;
}

static const char *basename_of(const char *path) {
  const char *name = path;
  for (const char *p = path; *p; ++p) {
    if (*p == '/'
#ifdef _WIN32
        || *p == '\\'
#endif
    )
      name = p + 1;
  }
  return name;
}

static size_t field_index(jb_json_span_t key) {
  for (size_t i = 0; i < COUNTOF(fields); ++i) {
    if (key.length == strlen(fields[i].name) &&
        memcmp(key.data, fields[i].name, key.length) == 0)
      return i;
  }
  return COUNTOF(fields);
}

static sc_manifest_status_t validate_fields(jb_json_tree_view_t root,
                                            sc_manifest_t *out) {
  jb_json_type_t kind = JB_JSON_NULL;
  size_t count = 0;
  if (jb_json_tree_type(root, &kind) != HAL_OK || kind != JB_JSON_OBJECT ||
      jb_json_tree_count(root, &count) != HAL_OK)
    return SC_MANIFEST_ERR_BAD_JSON;
  bool present[COUNTOF(fields)] = {false};
  for (size_t i = 0; i < count; ++i) {
    jb_json_tree_view_t member = {0};
    jb_json_span_t key = {0}, value = {0};
    if (jb_json_tree_at(root, i, &member) != HAL_OK ||
        jb_json_tree_key(member, &key) != HAL_OK ||
        jb_json_tree_type(member, &kind) != HAL_OK || kind != JB_JSON_STRING ||
        jb_json_tree_text(member, &value) != HAL_OK ||
        (value.length != 0 && memchr(value.data, '\0', value.length) != NULL))
      return SC_MANIFEST_ERR_BAD_JSON;
    const size_t field = field_index(key);
    if (field == COUNTOF(fields))
      return SC_MANIFEST_ERR_UNKNOWN_FIELD;
    if (value.length > fields[field].capacity)
      return SC_MANIFEST_ERR_FIELD_TOO_LONG;
    if (value.length == 0)
      return SC_MANIFEST_ERR_FIELD_EMPTY;
    present[field] = true;
    memcpy((char *)out + fields[field].offset, value.data, value.length);
  }
  for (size_t i = 0; i < REQUIRED_FIELDS; ++i) {
    if (!present[i])
      return SC_MANIFEST_ERR_MISSING_FIELD;
  }
  out->has_uf2_file = present[UF2_FIELD];
  out->has_signature = present[SIGNATURE_FIELD];
  if (out->has_uf2_file && !manifest_uf2_file_is_valid(out->uf2_file))
    return SC_MANIFEST_ERR_BAD_UF2_FILE;
  if (strlen(out->sha256_hex) != SC_MANIFEST_SHA256_HEX_LEN ||
      strspn(out->sha256_hex, "0123456789abcdef") != SC_MANIFEST_SHA256_HEX_LEN)
    return SC_MANIFEST_ERR_BAD_SHA256_FORMAT;
  const char *digits = "0123456789abcdef";
  for (size_t i = 0; i < JB_SHA256_DIGEST_BYTES; ++i) {
    const ptrdiff_t hi = strchr(digits, out->sha256_hex[i * 2]) - digits;
    const ptrdiff_t lo = strchr(digits, out->sha256_hex[i * 2 + 1]) - digits;
    out->sha256[i] = (uint8_t)(hi * 16 + lo);
  }
  return SC_MANIFEST_OK;
}

static sc_manifest_status_t load_tree(jb_json_span_t data,
                                      jb_json_tree_t **tree) {
  jb_json_error_t error = {0};
  const hal_status_t status = jb_json_tree_parse(
      data, &json_parse_limits, &json_tree_limits, 0, tree, &error);
  if (status == HAL_OK)
    return SC_MANIFEST_OK;
  return error.code == JB_JSON_ERROR_DUPLICATE_KEY
             ? SC_MANIFEST_ERR_DUPLICATE_FIELD
             : SC_MANIFEST_ERR_BAD_JSON;
}

sc_manifest_status_t sc_manifest_parse(const char *json, size_t json_len,
                                       sc_manifest_t *out) {
  if (!json || !out)
    return SC_MANIFEST_ERR_NULL_ARG;
  memset(out, 0, sizeof(*out));
  jb_json_tree_t *tree = NULL;
  jb_json_tree_view_t root = {0};
  sc_manifest_status_t status =
      load_tree((jb_json_span_t){json, json_len}, &tree);
  if (status == SC_MANIFEST_OK)
    status = jb_json_tree_root(tree, &root) == HAL_OK
                 ? validate_fields(root, out)
                 : SC_MANIFEST_ERR_BAD_JSON;
  jb_json_tree_destroy(tree);
  return status;
}

static sc_manifest_status_t read_file(const char *path, size_t limit,
                                      jb_file_data_t *out) {
  switch (jb_file_read(path, limit, out)) {
  case HAL_OK:
    return SC_MANIFEST_OK;
  case HAL_EOVERFLOW:
    return SC_MANIFEST_ERR_FILE_TOO_LARGE;
  case HAL_ENOENT:
  case HAL_EPERM:
  case HAL_ETYPE:
    return SC_MANIFEST_ERR_FILE_OPEN;
  default:
    return SC_MANIFEST_ERR_FILE_READ;
  }
}

sc_manifest_status_t sc_manifest_load_file(const char *path,
                                           sc_manifest_t *out) {
  if (!path || !out)
    return SC_MANIFEST_ERR_NULL_ARG;
  jb_file_data_t data = {0};
  sc_manifest_status_t status =
      read_file(path, SC_MANIFEST_MAX_JSON_SIZE, &data);
  if (status == SC_MANIFEST_OK)
    status = sc_manifest_parse(data.length ? (const char *)data.data : "",
                               data.length, out);
  jb_file_release(&data);
  return status;
}

static sc_manifest_status_t hash_file(const char *path,
                                      uint8_t digest[JB_SHA256_DIGEST_BYTES]) {
  jb_file_data_t data = {0};
  sc_manifest_status_t status =
      read_file(path, SC_MANIFEST_MAX_ARTIFACT_SIZE, &data);
  if (status == SC_MANIFEST_OK) {
    jb_sha256_context_t hash;
    jb_sha256_init(&hash);
    jb_sha256_update(&hash, data.data, data.length);
    jb_sha256_final(&hash, digest);
  }
  jb_file_release(&data);
  return status;
}

static sc_manifest_status_t
hash_file_hex(const char *artifact, char hex[SC_MANIFEST_SHA256_HEX_BUF_SIZE]) {
  uint8_t digest[JB_SHA256_DIGEST_BYTES];
  sc_manifest_status_t status = hash_file(artifact, digest);
  if (status == SC_MANIFEST_OK) {
    const char *digits = "0123456789abcdef";
    for (size_t i = 0; i < COUNTOF(digest); ++i) {
      hex[i * 2] = digits[digest[i] >> 4];
      hex[i * 2 + 1] = digits[digest[i] & 15u];
    }
    hex[SC_MANIFEST_SHA256_HEX_LEN] = '\0';
  }
  return status;
}

sc_manifest_status_t sc_manifest_verify_artifact(const sc_manifest_t *manifest,
                                                 const char *artifact) {
  if (!manifest || !artifact)
    return SC_MANIFEST_ERR_NULL_ARG;
  uint8_t digest[JB_SHA256_DIGEST_BYTES];
  const sc_manifest_status_t status = hash_file(artifact, digest);
  if (status != SC_MANIFEST_OK)
    return status;
  return memcmp(digest, manifest->sha256, sizeof(digest)) == 0
             ? SC_MANIFEST_OK
             : SC_MANIFEST_ERR_ARTIFACT_HASH_MISMATCH;
}

sc_manifest_status_t sc_manifest_check_uf2_name(const sc_manifest_t *manifest,
                                                const char *artifact) {
  if (!manifest || !artifact)
    return SC_MANIFEST_ERR_NULL_ARG;
  if (!manifest->has_uf2_file)
    return SC_MANIFEST_ERR_UF2_FILE_MISSING;
  return strcmp(manifest->uf2_file, basename_of(artifact)) == 0
             ? SC_MANIFEST_OK
             : SC_MANIFEST_ERR_UF2_FILE_MISMATCH;
}

static hal_status_t append(void *context, const char *data, size_t length) {
  return jb_string_append(context, data, length);
}

static sc_manifest_status_t publish(const char *path, const char *const *values,
                                    size_t count) {
  jb_string_t text = {0}, formatted = {0};
  unsigned char *work = NULL;
  jb_json_tree_t *tree = NULL;
  jb_json_tree_view_t root = {0};
  const jb_json_writer_limits_t limits = {SC_MANIFEST_MAX_JSON_SIZE, 1, 5, 64,
                                          4096};
  const jb_json_tree_format_t format = {SC_MANIFEST_MAX_JSON_SIZE, 2, false,
                                        true};
  size_t size = 0;
  sc_manifest_status_t result = SC_MANIFEST_ERR_FILE_WRITE;
  if (jb_string_init(&text, jb_heap_allocator()) != HAL_OK ||
      jb_string_init(&formatted, jb_heap_allocator()) != HAL_OK ||
      jb_json_writer_workspace_size(&limits, &size) != HAL_OK ||
      (work = malloc(size)) == NULL)
    goto done;
  jb_json_writer_t writer = {0};
  if (jb_json_writer_init(&writer, &limits, (jb_json_workspace_t){work, size},
                          append, &text) != HAL_OK ||
      jb_json_writer_object_begin(&writer) != HAL_OK)
    goto done;
  for (size_t i = 0; i < count; ++i) {
    if (strlen(values[i]) > fields[i].capacity) {
      result = SC_MANIFEST_ERR_FIELD_TOO_LONG;
      goto done;
    }
    if (jb_json_writer_key(&writer, span(fields[i].name)) != HAL_OK ||
        jb_json_writer_string(&writer, span(values[i])) != HAL_OK)
      goto done;
  }
  if (jb_json_writer_object_end(&writer) != HAL_OK ||
      jb_json_writer_finish(&writer, &size) != HAL_OK ||
      load_tree(span(jb_string_data(&text)), &tree) != SC_MANIFEST_OK ||
      jb_json_tree_root(tree, &root) != HAL_OK)
    goto done;
  sc_manifest_t manifest = {0};
  result = validate_fields(root, &manifest);
  bool changed = false;
  if (result == SC_MANIFEST_OK &&
      (jb_json_tree_format(root, &format, append, &formatted, &size) !=
           HAL_OK ||
       jb_string_append(&formatted, "\n", 1) != HAL_OK ||
       jb_file_write_atomic(path, jb_string_data(&formatted),
                            jb_string_size(&formatted), false,
                            &changed) != HAL_OK))
    result = SC_MANIFEST_ERR_FILE_WRITE;

done:
  jb_json_tree_destroy(tree);
  free(work);
  jb_string_destroy(&formatted);
  jb_string_destroy(&text);
  return result;
}

sc_manifest_status_t sc_manifest_write(const char *path, const char *artifact,
                                       const char *module, const char *version,
                                       const char *build) {
  if (!path || !artifact || !module || !version || !build)
    return SC_MANIFEST_ERR_NULL_ARG;
  char hex[SC_MANIFEST_SHA256_HEX_BUF_SIZE];
  const sc_manifest_status_t result = hash_file_hex(artifact, hex);
  if (result != SC_MANIFEST_OK)
    return result;
  const char *const values[] = {module, version, build, hex,
                                basename_of(artifact)};
  return publish(path, values, COUNTOF(values));
}

sc_manifest_status_t sc_manifest_resolve_uf2_path(const char *manifest_path,
                                                  const sc_manifest_t *manifest,
                                                  char *out_path,
                                                  size_t out_path_size) {
  if (manifest_path == NULL || manifest == NULL || out_path == NULL ||
      out_path_size == 0u) {
    return SC_MANIFEST_ERR_NULL_ARG;
  }
  out_path[0] = '\0';

  if (!manifest->has_uf2_file || manifest->uf2_file[0] == '\0') {
    return SC_MANIFEST_ERR_UF2_FILE_MISSING;
  }
  if (!manifest_uf2_file_is_valid(manifest->uf2_file)) {
    return SC_MANIFEST_ERR_BAD_UF2_FILE;
  }

  const char *last_slash = strrchr(manifest_path, '/');
  const char *last_backslash = strrchr(manifest_path, '\\');
  char path_sep = '/';
  if (last_backslash != NULL &&
      (last_slash == NULL || last_backslash > last_slash)) {
    last_slash = last_backslash;
    path_sep = '\\';
  }

  int n = 0;
  if (last_slash == NULL) {
    n = snprintf(out_path, out_path_size, "%s", manifest->uf2_file);
  } else {
    const size_t dir_len = (size_t)(last_slash - manifest_path);
    n = snprintf(out_path, out_path_size, "%.*s%c%s", (int)dir_len,
                 manifest_path, path_sep, manifest->uf2_file);
  }
  if (n < 0 || (size_t)n >= out_path_size) {
    out_path[0] = '\0';
    return SC_MANIFEST_ERR_FIELD_TOO_LONG;
  }
  return SC_MANIFEST_OK;
}

sc_manifest_status_t
sc_manifest_check_module_match(const sc_manifest_t *manifest,
                               const char *expected_module_name) {
  if (manifest == NULL || expected_module_name == NULL) {
    return SC_MANIFEST_ERR_NULL_ARG;
  }
  if (strcmp(manifest->module_name, expected_module_name) != 0) {
    return SC_MANIFEST_ERR_MODULE_MISMATCH;
  }
  return SC_MANIFEST_OK;
}

sc_manifest_status_t
sc_manifest_verify_signature(const sc_manifest_t *manifest) {
  (void)manifest;
  /* Phase 4 ships the hook only; ed25519 backend lands later. */
  return SC_MANIFEST_ERR_SIGNATURE_NOT_SUPPORTED;
}
