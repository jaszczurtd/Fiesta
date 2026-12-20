#include "modules.h"
#include <jb/process.h>
#include <jb/vector.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CPD_LIST_LIMIT (16u * 1024u * 1024u)

typedef struct {
  jb_string_t label;
  const char *path;
} cpd_file;

static hal_status_t sources(void *user, jb_process_stream_t stream,
                            const unsigned char *data, size_t length) {
  jb_string_t *output = user;
  if (stream == JB_PROCESS_STDERR)
    return fwrite(data, 1, length, stderr) == length ? HAL_OK : HAL_EIO;
  if (length > CPD_LIST_LIMIT - jb_string_size(output))
    return HAL_EOVERFLOW;
  return jb_string_append(output, (const char *)data, length);
}

static bool component(const char *path, const char *wanted) {
  const size_t size = strlen(wanted);
  while (path != NULL) {
    if (strncmp(path, wanted, size) == 0 &&
        (path[size] == '/' || path[size] == '\0'))
      return true;
    path = strchr(path, '/');
    if (path != NULL)
      ++path;
  }
  return false;
}

static bool module_named(const fm_registry *registry, const char *name,
                         size_t length) {
  for (size_t i = 0; i < registry->count; ++i)
    if (fm_equal((jb_json_span_t){name, length}, registry->modules[i].name))
      return true;
  return false;
}

static void scope(fm_context *c, const fm_registry *registry, const char *path,
                  jb_string_t *label) {
  const char *extension = strrchr(path, '.');
  char suffix[5] = {0};
  if (extension == NULL || strlen(extension) >= sizeof(suffix))
    return;
  for (size_t i = 0; extension[i] != '\0'; ++i) {
    const char byte = extension[i];
    suffix[i] = byte >= 'A' && byte <= 'Z' ? (char)(byte + ('a' - 'A')) : byte;
  }
  if (strcmp(suffix, ".py") == 0) {
    fm_append(c, label, "python");
    return;
  }
  if (strcmp(suffix, ".c") != 0 && strcmp(suffix, ".cc") != 0 &&
      strcmp(suffix, ".cpp") != 0 && strcmp(suffix, ".cxx") != 0)
    return;
  const bool tool = strncmp(path, "tools/", 6) == 0;
  if (!tool && strncmp(path, "src/", 4) != 0 && strncmp(path, "tests/", 6) != 0)
    return;
  if (component(path, "tests")) {
    fm_append(c, label, "tests");
    return;
  }
  const char *top = path + (tool ? 6 : 4);
  const char *separator = strchr(top, '/');
  if (separator == NULL) {
    fm_error(c, "source is missing a component directory: %s", path);
    return;
  }
  const size_t length = (size_t)(separator - top);
  if (tool) {
    fm_printf(c, label, "production_tools_%.*s", (int)length, top);
  } else if (fm_equal((jb_json_span_t){top, length}, "common")) {
    const char *subdirectory = separator + 1;
    const char *slash = strchr(subdirectory, '/');
    if (slash != NULL)
      fm_printf(c, label, "production_common_%.*s", (int)(slash - subdirectory),
                subdirectory);
    else
      fm_append(c, label, "production_common");
  } else if (module_named(registry, top, length)) {
    fm_printf(c, label, "production_%.*s", (int)length, top);
  } else {
    fm_error(c, "%s: src/%.*s is not a module in modules.json", path,
             (int)length, top);
  }
}

static int compare_sources(const void *left, const void *right) {
  const cpd_file *a = left, *b = right;
  const char *a_label = jb_string_data(&a->label);
  const char *b_label = jb_string_data(&b->label);
  const bool a_python = strcmp(a_label, "python") == 0;
  const bool b_python = strcmp(b_label, "python") == 0;
  if (a_python != b_python)
    return a_python ? 1 : -1;
  const int result = strcmp(a_label, b_label);
  return result == 0 ? strcmp(a->path, b->path) : result;
}

static void report(fm_context *c, jb_vector_t *files, jb_string_t *json) {
  const size_t count = jb_vector_size(files);
  if (count > 1)
    qsort(jb_vector_data(files), count, sizeof(cpd_file), compare_sources);
  fm_append(c, json, "[");
  for (size_t i = 0; i < count && c->status == HAL_OK;) {
    const cpd_file *first = jb_vector_const_at(files, i);
    const char *label = jb_string_data(&first->label);
    const bool python = strcmp(label, "python") == 0;
    fm_append(c, json, i == 0 ? "{\"label\":" : ",{\"label\":");
    fm_json(c, json, label);
    fm_printf(c, json,
              ",\"language\":\"%s\",\"minimumTokens\":%d,\"sources\":[",
              python ? "python" : "cpp", python ? 50 : 100);
    const char *previous = NULL;
    for (; i < count && c->status == HAL_OK; ++i) {
      const cpd_file *file = jb_vector_const_at(files, i);
      if (strcmp(label, jb_string_data(&file->label)) != 0)
        break;
      if (previous != NULL && strcmp(previous, file->path) == 0)
        continue;
      if (previous != NULL)
        fm_append(c, json, ",");
      fm_json(c, json, file->path);
      previous = file->path;
    }
    fm_append(c, json, "]}");
  }
  fm_append(c, json, "]\n");
}

int fm_cpd_scopes(const char *root) {
  fm_context c;
  fm_init(&c);
  fm_registry registry = {0};
  jb_string_t listed = {0}, json = {0}, full = {0};
  jb_vector_t files = {0};
  fm_load(&c, root, &registry);
  fm_status(&c, jb_string_init(&listed, jb_heap_allocator()));
  fm_status(&c, jb_string_init(&json, jb_heap_allocator()));
  fm_status(&c, jb_string_init(&full, jb_heap_allocator()));
  fm_status(&c, jb_vector_init(&files, sizeof(cpd_file), jb_heap_allocator()));
  const char *const arguments[] = {
      "ls-files", "-z", "--cached", "--others", "--exclude-standard", NULL};
  const jb_process_options_t options = {.executable = FIESTA_GIT_COMMAND,
                                        .working_directory = root,
                                        .arguments = arguments,
                                        .output = sources,
                                        .context = &listed};
  jb_process_result_t result = {0};
  if (c.status == HAL_OK) {
    fm_status(&c, jb_process_run(&options, &result));
    if (c.status == HAL_OK && (!result.exited || result.exit_code != 0))
      fm_error(&c, "could not enumerate Fiesta sources");
  }
  const char *path = jb_string_data(&listed);
  const char *const end = path + jb_string_size(&listed);
  while (path < end && c.status == HAL_OK) {
    const char *nul = memchr(path, '\0', (size_t)(end - path));
    if (nul == NULL) {
      fm_error(&c, "incomplete Git source list");
      break;
    }
    fm_status(&c, jb_string_assign(&full, "", 0));
    fm_printf(&c, &full, "%s/%s", root, path);
    jb_fs_info_t info = {0};
    if (jb_fs_status(jb_string_data(&full), true, &info) == HAL_OK &&
        info.kind == JB_FS_REGULAR) {
      cpd_file file = {.path = path};
      fm_status(&c, jb_string_init(&file.label, jb_heap_allocator()));
      scope(&c, &registry, path, &file.label);
      if (c.status == HAL_OK && jb_string_size(&file.label) != 0) {
        const hal_status_t stored = jb_vector_append(&files, &file, 1);
        fm_status(&c, stored);
        if (stored == HAL_OK)
          file.label = (jb_string_t){0};
      }
      jb_string_destroy(&file.label);
    }
    path = nul + 1;
  }
  report(&c, &files, &json);
  if (c.status == HAL_OK &&
      fwrite(jb_string_data(&json), 1, jb_string_size(&json), stdout) !=
          jb_string_size(&json))
    fm_status(&c, HAL_EIO);
  if (c.status != HAL_OK)
    fprintf(stderr, "error: %s\n",
            jb_string_size(&c.error) != 0 ? jb_string_data(&c.error)
                                          : hal_status_to_string(c.status));
  const bool ok = c.status == HAL_OK;
  for (size_t i = 0; i < jb_vector_size(&files); ++i) {
    cpd_file *file = jb_vector_at(&files, i);
    jb_string_destroy(&file->label);
  }
  jb_vector_destroy(&files);
  jb_string_destroy(&full);
  jb_string_destroy(&json);
  jb_string_destroy(&listed);
  jb_string_destroy(&c.error);
  fm_destroy(&registry);
  return ok ? 0 : 1;
}
