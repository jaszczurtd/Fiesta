/* HAL owns templates, launch profiles and editor policy. Fiesta adds its
 * module registry, shared sources and the tasks outside the HAL templates. */
#include "modules.h"
#include <jb/vector.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  const char *root, *hal, *jh;
  jb_vector_t outputs;
} workspace;
typedef struct {
  jb_string_t path, text;
} document;

static const jb_json_tree_limits_t limits = {100000, 128, 16 * 1024 * 1024,
                                             64 * 1024 * 1024};
static const char hook_label[] = "Project: Configure Git hooks";

static void parse(fm_context *c, const jb_string_t *json,
                  jb_json_tree_t **tree) {
  if (c->status == HAL_OK)
    fm_status(c, fm_parse_json((jb_json_span_t){jb_string_data(json),
                                                jb_string_size(json)},
                               tree));
}
static void hook(fm_context *c, jb_string_t *json, const char *prefix) {
  fm_printf(
      c, json,
      "{\"label\":\"%s\",\"detail\":\"Auto-run on folder open - set "
      "core.hooksPath to repo .githooks\",\"type\":\"process\","
      "\"command\":\"cmake\",\"windows\":{\"command\":\"cmake\"},"
      "\"args\":[\"-P\",\"${workspaceFolder}/%sscripts/"
      "configure_git_hooks.cmake\"],"
      "\"runOptions\":{\"runOn\":\"folderOpen\"},"
      "\"presentation\":{\"echo\":true,\"reveal\":\"never\",\"focus\":false,"
      "\"panel\":\"dedicated\",\"showReuseMessage\":false},\"problemMatcher\":["
      "]}",
      hook_label, prefix);
}

/* Keep the Linux command and its presentation. Windows must fail explicitly. */
static void quality(fm_context *c, jb_string_t *json, fm_value item,
                    jb_json_span_t label) {
  jb_string_t windows = {0};
  fm_string(&windows);
  fm_printf(
      c, &windows,
      "{\"command\":\"powershell.exe\",\"args\":[\"-NoProfile\",\"-Command\","
      "\"Write-Error '%.*s is Linux-only (P2); use the existing Ubuntu CI or a "
      "Linux shell.'; exit 8\"]}",
      (int)label.length, label.data);
  jb_json_tree_t *tree = NULL, *command = NULL;
  parse(c, &windows, &command);
  if (c->status == HAL_OK)
    fm_status(c, jb_json_tree_copy(item, &limits, &tree));
  if (c->status == HAL_OK)
    fm_status(c, jb_json_tree_set(tree, (jb_json_span_t){"windows", 7},
                                  fm_root(command)));
  fm_format(c, json, fm_root(tree));
  jb_json_tree_destroy(tree);
  jb_json_tree_destroy(command);
  jb_string_destroy(&windows);
}

static bool generated_task(fm_value tasks, fm_value task,
                           jb_json_span_t label) {
  jb_json_span_t command = {0};
  if (jb_json_tree_text(fm_get(task, "command"), &command) == HAL_OK &&
      fm_equal(command, "${config:jaszczurhal.vscodeEntry}"))
    return true; /* Includes removed assemblies and variants. */
  for (size_t i = 0; i < fm_count(tasks); ++i) {
    jb_json_span_t value = {0};
    if (jb_json_tree_text(fm_get(fm_at(tasks, i), "label"), &value) == HAL_OK &&
        value.length == label.length &&
        memcmp(value.data, label.data, value.length) == 0)
      return true;
  }
  return false;
}

static void custom_tasks(fm_context *c, jb_string_t *json, fm_value current,
                         fm_value generated) {
  bool comma = fm_count(generated) != 0;
  for (size_t i = 0; c->status == HAL_OK && i < fm_count(current); ++i) {
    const fm_value task = fm_at(current, i);
    jb_json_span_t label = {"", 0};
    (void)jb_json_tree_text(fm_get(task, "label"), &label);
    if (fm_type(task) != JB_JSON_OBJECT ||
        generated_task(generated, task, label))
      continue;
    if (comma)
      fm_append(c, json, ",");
    comma = true;
    if (fm_equal(label, hook_label))
      hook(c, json, "../../");
    else if (fm_equal(label, "Quality: Cppcheck baseline") ||
             fm_equal(label, "Quality: MISRA scan"))
      quality(c, json, task, label);
    else
      fm_format(c, json, task);
  }
}

static fm_value generate(fm_context *c, const workspace *ws,
                         const char *project, const char *name, bool fresh,
                         jb_json_tree_t **tree) {
  const char *args[] = {"ide",
                        "vscode",
                        "sync",
                        "--project",
                        project,
                        "--root",
                        ws->hal,
                        "--name",
                        name,
                        "--dry-run",
                        "--json",
                        fresh ? "--template-only" : "--file",
                        fresh ? NULL : "scripts/vscode.json",
                        NULL};
  jb_string_t output[2] = {{0}};
  for (size_t i = 0; i < COUNTOF(output); ++i)
    fm_string(&output[i]);
  fm_command(c, ws->jh, args, ws->root, output);
  parse(c, &output[0], tree);
  for (size_t i = 0; i < COUNTOF(output); ++i)
    jb_string_destroy(&output[i]);
  const fm_value files = fm_get(fm_root(*tree), "files");
  if (fm_type(files) != JB_JSON_OBJECT)
    fm_error(c, "missing VS Code files for %s", name);
  return files;
}

static void queue(fm_context *c, workspace *ws, const char *dir,
                  const char *name, fm_value value, uint32_t indent) {
  document file = {0};
  fm_string(&file.path);
  fm_string(&file.text);
  fm_printf(c, &file.path, "%s/.vscode/%s", dir, name);
  fm_pretty(c, &file.text, value, indent);
  fm_append(c, &file.text, "\n");
  if (c->status == HAL_OK)
    fm_status(c, jb_vector_append(&ws->outputs, &file, 1));
  if (c->status != HAL_OK) {
    jb_string_destroy(&file.path);
    jb_string_destroy(&file.text);
  }
}

static void queue_json(fm_context *c, workspace *ws, const char *dir,
                       const char *name, const jb_string_t *json,
                       uint32_t indent) {
  jb_json_tree_t *tree = NULL;
  parse(c, json, &tree);
  queue(c, ws, dir, name, fm_root(tree), indent);
  jb_json_tree_destroy(tree);
}

static void tasks(fm_context *c, workspace *ws, const char *dir,
                  fm_value desired) {
  jb_string_t path = {0}, text = {0};
  fm_string(&path);
  fm_string(&text);
  fm_printf(c, &path, "%s/.vscode/tasks.json", dir);
  jb_json_tree_t *current = NULL;
  fm_read(c, jb_string_data(&path), &current);
  const fm_value generated = fm_get(desired, "tasks");
  fm_append(c, &text, "{\"version\":");
  fm_format(c, &text, fm_get(desired, "version"));
  fm_append(c, &text, ",\"inputs\":");
  fm_format(c, &text, fm_get(desired, "inputs"));
  fm_append(c, &text, ",\"tasks\":[");
  for (size_t i = 0; c->status == HAL_OK && i < fm_count(generated); ++i) {
    if (i)
      fm_append(c, &text, ",");
    fm_format(c, &text, fm_at(generated, i));
  }
  custom_tasks(c, &text, fm_get(fm_root(current), "tasks"), generated);
  fm_append(c, &text, "]}");
  queue_json(c, ws, dir, "tasks.json", &text, 2);
  jb_json_tree_destroy(current);
  jb_string_destroy(&text);
  jb_string_destroy(&path);
}

/* Neither an external HAL used to check a candidate pin nor a private
 * snapshot of the index changes the location of the submodule. */
static void settings(fm_context *c, workspace *ws, const char *dir,
                     fm_value generated) {
  jb_json_tree_t *tree = NULL, *current = NULL, *overlay = NULL;
  jb_string_t path = {0}, paths = {0}, command = {0};
  fm_string(&path);
  fm_string(&paths);
  fm_string(&command);
  fm_printf(c, &path, "%s/.vscode/settings.json", dir);
  fm_read(c, jb_string_data(&path), &current);
  const fm_value source = fm_root(current);
  const fm_value entry = fm_get(source, "jaszczurhal.vscodeEntry");
  char *unix_entry = fm_type(entry) == JB_JSON_STRING
                         ? fm_text(c, entry, "jaszczurhal.vscodeEntry", false)
                         : NULL;
  fm_append(c, &command,
            unix_entry && *unix_entry
                ? unix_entry
                : "../JaszczurHAL/vscode/entry/jh-vscode");
  free(unix_entry);
  fm_append(c, &paths, "{\"jaszczurhal.vscodeEntry\":");
  fm_json(c, &paths, jb_string_data(&command));
  fm_append(c, &paths, ",\"jaszczurhal.vscodeEntryWindows\":");
  fm_append(c, &command, ".cmd");
  fm_json(c, &paths, jb_string_data(&command));
  fm_append(c, &paths, "}");
  parse(c, &paths, &overlay);
  if (c->status == HAL_OK)
    fm_status(c, jb_json_tree_copy(generated, &limits, &tree));
  if (c->status == HAL_OK) {
    static const char name[] = "jaszczurhal.root";
    const jb_json_span_t key = {name, sizeof name - 1};
    const fm_value location = fm_get(source, key.data);
    fm_status(c, location.tree && fm_type(location) != JB_JSON_NULL
                     ? jb_json_tree_set(tree, key, location)
                     : jb_json_tree_erase(tree, key));
  }
  if (c->status == HAL_OK)
    fm_status(c, jb_json_tree_merge(tree, fm_root(overlay)));
  queue(c, ws, dir, "settings.json", fm_root(tree), 4);
  jb_string_destroy(&path);
  jb_string_destroy(&paths);
  jb_string_destroy(&command);
  jb_json_tree_destroy(current);
  jb_json_tree_destroy(overlay);
  jb_json_tree_destroy(tree);
}

static void project(fm_context *c, workspace *ws, const fm_module *module) {
  const char *name = module->name;
  if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 ||
      strpbrk(name, ";:")) {
    fm_error(c, "invalid firmware directory %s", name);
    return;
  }
  jb_string_t dir = {0}, path = {0}, manifest = {0};
  fm_string(&dir);
  fm_string(&path);
  fm_string(&manifest);
  fm_printf(c, &dir, "%s/src/%s", ws->root, name);
  const char *folder = jb_string_data(&dir);
  jb_json_tree_t *generated = NULL, *fresh = NULL;
  const fm_value files = generate(c, ws, folder, name, false, &generated);
  const fm_value defaults = generate(c, ws, folder, name, true, &fresh);
  fm_printf(c, &path, "%s/.vscode/jaszczurhal.project.json", folder);
  fm_apply_sources(c, jb_string_data(&path), module, ws->root, &manifest);
  queue_json(c, ws, folder, "jaszczurhal.project.json", &manifest, 4);
  tasks(c, ws, folder, fm_get(defaults, "tasks.json"));
  settings(c, ws, folder, fm_get(files, "settings.json"));
  queue(c, ws, folder, "keybindings.reference.json",
        fm_get(files, "keybindings.reference.json"), 4);
  jb_string_t hardware = {0};
  fm_string(&hardware);
  fm_printf(c, &hardware, "%s/device_tree.json", folder);
  jb_fs_info_t info = {0};
  if (c->status == HAL_OK &&
      jb_fs_status(jb_string_data(&hardware), true, &info) == HAL_OK &&
      info.kind == JB_FS_REGULAR)
    queue(c, ws, folder, "launch.json", fm_get(files, "launch.json"), 4);
  jb_string_destroy(&hardware);
  jb_json_tree_destroy(generated);
  jb_json_tree_destroy(fresh);
  jb_string_destroy(&manifest);
  jb_string_destroy(&path);
  jb_string_destroy(&dir);
}

static bool finish(fm_context *c, workspace *ws, bool check) {
  bool stale = false;
  for (size_t i = 0; i < jb_vector_size(&ws->outputs); ++i) {
    document *file = jb_vector_at(&ws->outputs, i);
    const char *path = jb_string_data(&file->path);
    if (c->status == HAL_OK && !fm_current(c, path, &file->text)) {
      bool changed = false;
      if (c->status == HAL_OK && !check)
        fm_status(c, fm_publish(path, &file->text, &changed));
      if (check)
        fprintf(stderr, "out of date: %s\n", path);
      if (changed)
        puts(path + strlen(ws->root) + 1);
      stale = true;
    }
    jb_string_destroy(&file->path);
    jb_string_destroy(&file->text);
  }
  jb_vector_destroy(&ws->outputs);
  return stale;
}

int fm_vscode(const char *root, const char *hal, const char *jh, bool check) {
  workspace ws = {.root = root, .hal = hal, .jh = jh};
  fm_context c;
  fm_init(&c);
  fm_registry registry = {0};
  fm_status(&c,
            jb_vector_init(&ws.outputs, sizeof(document), jb_heap_allocator()));
  fm_load(&c, root, &registry);
  for (size_t i = 0; c.status == HAL_OK && i < registry.count; ++i)
    if (registry.modules[i].firmware)
      project(&c, &ws, &registry.modules[i]);
  jb_string_t text = {0};
  fm_string(&text);
  fm_append(&c, &text, "{\"version\":\"2.0.0\",\"tasks\":[");
  hook(&c, &text, "");
  fm_append(&c, &text, "]}");
  queue_json(&c, &ws, root, "tasks.json", &text, 4);
  jb_string_destroy(&text);
  /* Render all modules before touching the first file. */
  const bool stale = finish(&c, &ws, check);
  if (fflush(stdout) != 0)
    fm_status(&c, HAL_EIO);
  if (c.status != HAL_OK)
    fprintf(stderr, "error: %s\n",
            jb_string_size(&c.error) ? jb_string_data(&c.error)
                                     : hal_status_to_string(c.status));
  const int result = c.status != HAL_OK || (check && stale);
  fm_destroy(&registry);
  jb_string_destroy(&c.error);
  return result;
}
