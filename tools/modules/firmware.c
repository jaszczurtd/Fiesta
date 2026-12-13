#include "modules.h"
#include "sc_manifest.h"

#include <jb/unicode.h>
#include <jb/utf8.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CONFIG_LIMIT = 1024 * 1024 };

static int print_text(jb_json_span_t text) {
  return (text.length &&
          fwrite(text.data, 1, text.length, stdout) != text.length) ||
         putchar('\n') == EOF;
}

static jb_json_span_t span(const char *text) {
  return (jb_json_span_t){text, strlen(text)};
}

static int find_uf2(void) {
  jb_string_t input = {0};
  hal_status_t status = jb_string_init(&input, jb_heap_allocator());
  char chunk[4096];
  for (size_t n;
       status == HAL_OK && (n = fread(chunk, 1, sizeof(chunk), stdin)) != 0;)
    status = n > CONFIG_LIMIT - jb_string_size(&input)
                 ? HAL_EOVERFLOW
                 : jb_string_append(&input, chunk, n);
  jb_json_tree_t *tree = NULL;
  if (status == HAL_OK && !ferror(stdin))
    status = fm_parse_json(
        (jb_json_span_t){jb_string_data(&input), jb_string_size(&input)},
        &tree);
  int result = 1;
  const fm_value root = fm_root(tree);
  if (status == HAL_OK && fm_type(root) == JB_JSON_OBJECT) {
    fm_context context;
    fm_init(&context);
    const fm_value value = fm_get(fm_get(root, "artifacts"), "uf2");
    char *path = fm_type(value) == JB_JSON_STRING
                     ? fm_text(&context, value, "artifacts.uf2", false)
                     : NULL;
    jb_fs_info_t info = {0};
    result = context.status != HAL_OK;
    if (path && *path && jb_fs_status(path, true, &info) == HAL_OK &&
        info.kind == JB_FS_REGULAR)
      result = print_text(span(path));
    free(path);
    jb_string_destroy(&context.error);
  }
  jb_json_tree_destroy(tree);
  jb_string_destroy(&input);
  return result;
}

static const char *skip_space(const char *p, const char *end) {
  while (p < end) {
    uint32_t scalar = 0;
    size_t width = 0;
    jb_unicode_properties_t properties = {0};
    if (jb_utf8_decode(p, (size_t)(end - p), &scalar, &width) != HAL_OK ||
        jb_unicode_properties(scalar, &properties) != HAL_OK ||
        !properties.whitespace)
      break;
    p += width;
  }
  return p;
}

static const char *token(const char *p, const char *end, const char *expected) {
  const size_t size = strlen(expected);
  if ((size_t)(end - p) <= size || memcmp(p, expected, size) != 0)
    return end;
  const char *next = skip_space(p + size, end);
  return next == p + size ? end : next;
}

static void read_config(const char *path, jb_file_data_t *config) {
  if (jb_file_read(path, CONFIG_LIMIT, config) != HAL_OK)
    return;
  /* Match text-mode UTF-8 reads with errors="ignore". */
  uint8_t *data = config->data;
  size_t used = 0;
  for (size_t i = 0; i < config->length;) {
    if (data[i] == '\r') {
      data[used++] = '\n';
      i += (i + 1 < config->length && data[i + 1] == '\n') ? 2 : 1;
      continue;
    }
    uint32_t scalar = 0;
    size_t width = 0;
    if (jb_utf8_decode((const char *)data + i, config->length - i, &scalar,
                       &width) != HAL_OK) {
      ++i;
      continue;
    }
    memmove(data + used, data + i, width);
    used += width;
    i += width;
  }
  config->length = used;
}

static jb_json_span_t macro_value(const jb_file_data_t *file, const char *name,
                                  const char *fallback) {
  if (file->length == 0)
    return span(fallback);
  const char *start = (const char *)file->data;
  const char *end = start + file->length;
  for (const char *line = start; line < end;) {
    const char *newline = memchr(line, '\n', (size_t)(end - line));
    const char *line_end = newline ? newline : end;
    const char *p = skip_space(line, line_end);
    if (p < line_end && *p == '#') {
      p = token(skip_space(p + 1, end), end, "define");
      p = token(p, end, name);
      if (p < end && *p == '"') {
        ++p;
        const char *quote = memchr(p, '"', (size_t)(end - p));
        if (quote && quote > p && !memchr(p, '\0', (size_t)(quote - p)))
          return (jb_json_span_t){p, (size_t)(quote - p)};
      }
    }
    line = newline ? newline + 1 : end;
  }
  return span(fallback);
}

static int report(sc_manifest_status_t status, const char *path) {
  if (status != SC_MANIFEST_OK)
    fprintf(stderr, "firmware manifest: %s: %s\n", path,
            sc_manifest_status_str(status));
  return status != SC_MANIFEST_OK;
}

static int write_manifest(char **argv) {
  jb_file_data_t config = {0};
  read_config(argv[4], &config);
  const jb_json_span_t version = macro_value(&config, "FW_VERSION", argv[5]);
  const jb_json_span_t build = macro_value(&config, "BUILD_ID", argv[6]);
  char version_text[SC_MANIFEST_FW_VERSION_MAX + 1] = {0};
  char build_text[SC_MANIFEST_BUILD_ID_MAX + 1] = {0};
  sc_manifest_status_t status = SC_MANIFEST_ERR_FIELD_TOO_LONG;
  if (version.length < sizeof(version_text) &&
      build.length < sizeof(build_text)) {
    memcpy(version_text, version.data, version.length);
    memcpy(build_text, build.data, build.length);
    status =
        sc_manifest_write(argv[1], argv[2], argv[3], version_text, build_text);
  }
  jb_file_release(&config);
  if (status == SC_MANIFEST_ERR_FILE_OPEN ||
      status == SC_MANIFEST_ERR_FILE_READ ||
      status == SC_MANIFEST_ERR_FILE_TOO_LARGE)
    return report(status, argv[2]);
  return report(status, argv[1]);
}

static int verify_manifest(const char *path, const char *artifact,
                           const char *module) {
  sc_manifest_t manifest = {0};
  sc_manifest_status_t status = sc_manifest_load_file(path, &manifest);
  if (status == SC_MANIFEST_OK)
    status = sc_manifest_check_uf2_name(&manifest, artifact);
  if (status == SC_MANIFEST_OK)
    status = sc_manifest_check_module_match(&manifest, module);
  if (status != SC_MANIFEST_OK)
    return report(status, path);
  return report(sc_manifest_verify_artifact(&manifest, artifact), artifact);
}

int fm_firmware(int argc, char **argv) {
  if (argc == 1 && strcmp(argv[0], "--help") == 0) {
    puts("fiesta-modules firmware uf2 < CONFIG_JSON\n"
         "fiesta-modules firmware write MANIFEST ARTIFACT MODULE CONFIG "
         "VERSION BUILD\n"
         "fiesta-modules firmware verify MANIFEST ARTIFACT MODULE");
    return 0;
  }
  if (argc == 1 && strcmp(argv[0], "uf2") == 0)
    return find_uf2();
  if (argc == 7 && strcmp(argv[0], "write") == 0)
    return write_manifest(argv);
  if (argc == 4 && strcmp(argv[0], "verify") == 0)
    return verify_manifest(argv[1], argv[2], argv[3]);
  fputs("error: expected a firmware command, see firmware --help\n", stderr);
  return 2;
}
