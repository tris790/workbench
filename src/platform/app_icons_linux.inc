// Resolve the same application on the launcher and thumbnail workers.
typedef struct { const char *exe, *option; } Terminal;
static const Terminal terminals[] = {
    {"xdg-terminal-exec", "--dir="}, {"konsole", "--workdir"}, {"ghostty", "--working-directory="},
    {"gnome-terminal", "--working-directory"}, {"kitty", "--directory"}, {"alacritty", "--working-directory"},
    {"foot", "--working-directory"}, {"xfce4-terminal", "--working-directory"}, {"wezterm", "start"}
};

// KConfig allows nested groups like [Colors:Header][Inactive], which make
// GLib's INI parser reject the entire file. Read only the two flat keys we use.
static char *kde_value(const char *group, const char *key) {
    g_autofree char *path = g_build_filename(g_get_user_config_dir(), "kdeglobals", NULL);
    g_autofree char *contents = NULL;
    if (!g_file_get_contents(path, &contents, NULL, NULL)) return NULL;
    g_auto(GStrv) lines = g_strsplit(contents, "\n", -1);
    bool inside = false;
    for (int i = 0; lines[i]; i++) {
        char *line = g_strstrip(lines[i]);
        if (*line == '[') inside = !strcmp(line, group);
        else if (inside && g_str_has_prefix(line, key) && line[strlen(key)] == '=')
            return g_strdup(g_strstrip(line + strlen(key) + 1));
    }
    return NULL;
}

static const Terminal *known_terminal(const char *program) {
    g_autofree char *base = g_path_get_basename(program);
    for (size_t i = 0; i < G_N_ELEMENTS(terminals); i++)
        if (!strcmp(terminals[i].exe, base)) return &terminals[i];
    return NULL;
}

static const Terminal *terminal_app(void) {
    g_autofree char *preferred = kde_value("[General]", "TerminalApplication");
    const char *choices[] = {g_getenv("TERMINAL"), preferred, NULL};
    for (size_t i = 0; i < G_N_ELEMENTS(choices); i++) {
        if (!choices[i] && i + 1 < G_N_ELEMENTS(choices)) continue;
        g_autofree char *base = choices[i] ? g_path_get_basename(choices[i]) : NULL;
        for (size_t j = 0; j < G_N_ELEMENTS(terminals); j++) {
            const Terminal *app = &terminals[j];
            if (base && strcmp(app->exe, base)) continue;
            g_autofree char *found = g_find_program_in_path(app->exe);
            if (found) return app;
        }
    }
    return NULL;
}

bool open_terminal(const char *path, const char *program, const char **args, int count, bool custom,
                   char *error, int capacity) {
    const Terminal *app = *program ? known_terminal(program) : terminal_app();
    if (!app && !*program) return result(SDL_SetError("No supported terminal found"), error, capacity);
    const char *exe = *program ? program : app->exe;
    // Other terminals start in the working directory they inherit.
    if (custom || !app) return launch_in(path, exe, args, count, error, capacity);
    if (g_str_has_suffix(app->option, "=")) {
        g_autofree char *dir = g_strconcat(app->option, path, NULL);
        return launch_with(path, exe, (const char *[]){dir}, 1, args, count, error, capacity);
    }
    if (!strcmp(app->exe, "wezterm"))
        return launch_with(path, exe, (const char *[]){"start", "--cwd", path}, 3, args, count, error, capacity);
    return launch_with(path, exe, (const char *[]){app->option, path}, 2, args, count, error, capacity);
}

static GAppInfo *desktop_for(const char *exe) {
    g_autofree char *base = g_path_get_basename(exe);
    g_autofree char *id = g_strconcat(base, ".desktop", NULL);
    GDesktopAppInfo *direct = g_desktop_app_info_new(id);
    if (direct) return G_APP_INFO(direct);
    GList *all = g_app_info_get_all();
    GAppInfo *match = NULL;
    for (GList *it = all; it; it = it->next) {
        const char *cmd = g_app_info_get_executable(it->data);
        if (!cmd || !g_app_info_get_icon(it->data)) continue;
        g_autofree char *name = g_path_get_basename(cmd);
        if (!strcmp(name, base)) {
            match = g_object_ref(it->data);
            break;
        }
    }
    g_list_free_full(all, g_object_unref);
    return match;
}

static char *unit_app_id(const char *executable) {
    g_autoptr(GAppInfo) app = desktop_for(executable);
    char *id = desktop_id(app);
    return id ? id : g_path_get_basename(executable);
}

static char *theme_file(const char *root, const char *theme, const char *name) {
    const char *sizes[] = {"32", "48", "24", "22", "16", "64", "128", "256", "512"};
    g_autofree char *dir = g_build_filename(root, theme, NULL);
    if (!g_file_test(dir, G_FILE_TEST_IS_DIR)) return NULL;
    for (size_t i = 0; i < G_N_ELEMENTS(sizes); i++) {
        const char *size = sizes[i];
        g_autofree char *png = g_strdup_printf("%s/%sx%s/apps/%s.png", dir, size, size, name);
        if (g_file_test(png, G_FILE_TEST_IS_REGULAR)) return SDL_strdup(png);
#ifdef WB_SVG
        g_autofree char *svg = g_strdup_printf("%s/apps/%s/%s.svg", dir, size, name);
        if (g_file_test(svg, G_FILE_TEST_IS_REGULAR)) return SDL_strdup(svg);
#endif
    }
#ifdef WB_SVG
    g_autofree char *svg = g_strdup_printf("%s/scalable/apps/%s.svg", dir, name);
    if (g_file_test(svg, G_FILE_TEST_IS_REGULAR)) return SDL_strdup(svg);
#endif
    return NULL;
}

static char *named_icon(const char *name) {
    if (!name || !*name || strchr(name, '/')) return NULL;
    g_autofree char *theme = kde_value("[Icons]", "Theme");
    const char *themes[] = {theme, "hicolor", "breeze", "Adwaita"};
    const char *const *dirs = g_get_system_data_dirs();
    g_autofree char *local = g_build_filename(g_get_home_dir(), ".icons", NULL);
    for (size_t i = 0; i < G_N_ELEMENTS(themes); i++) {
        if (!themes[i] || !safe_name(themes[i])) continue;
        char *found = theme_file(local, themes[i], name);
        if (found) return found;
        for (int j = -1; j < 0 || dirs[j]; j++) {
            const char *base = j < 0 ? g_get_user_data_dir() : dirs[j];
            g_autofree char *root = g_build_filename(base, "icons", NULL);
            found = theme_file(root, themes[i], name);
            if (found) return found;
        }
    }
    for (int j = 0; dirs[j]; j++) {
        g_autofree char *png = g_strdup_printf("%s/pixmaps/%s.png", dirs[j], name);
        if (g_file_test(png, G_FILE_TEST_IS_REGULAR)) return SDL_strdup(png);
    }
    return NULL;
}

SDL_Surface *application_icon(bool terminal, const char *program, char **file) {
    const Terminal *term = terminal && !*program ? terminal_app() : NULL;
    if (terminal && !*program && !term) return NULL;
    const char *exe = term ? term->exe : program;
    g_autoptr(GAppInfo) app = *exe ? desktop_for(exe) : text_editor();
    GIcon *icon = app ? g_app_info_get_icon(app) : NULL;
    if (G_IS_FILE_ICON(icon)) {
        const char *path = g_file_peek_path(g_file_icon_get_file(G_FILE_ICON(icon)));
        if (path) *file = SDL_strdup(path);
    } else if (G_IS_THEMED_ICON(icon)) {
        const char *const *names = g_themed_icon_get_names(G_THEMED_ICON(icon));
        for (int i = 0; names[i] && !*file; i++) *file = named_icon(names[i]);
    }
    if (!*file && *exe) {
        g_autofree char *base = g_path_get_basename(exe);
        *file = named_icon(base);
    }
    return NULL;
}
