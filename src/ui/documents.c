#include "bridge.h"
#include "canvas/canvas.h"
#include "core/filetypes.h"
#include "markdown/markdown.h"
#include <gio/gio.h>
#include <stdatomic.h>
#include <string.h>

// The worker owns the serialized text or an immutable canvas snapshot.
// No worker touches the live editor, the SDL renderer or borrowed Blood data.
typedef struct {
    SDL_Thread *thread;
    atomic_bool done;
    bool load, export, transparent;
    char *path, *expected, *etag;
    void *data;
    size_t size;
    Uint64 revision;
    Canvas *canvas;
    Markdown *markdown;
    GError *error;
} DocumentJob;

typedef struct {
    Canvas *canvas;
    Markdown *markdown;
    DocumentJob *job;
    char *etag;
    char error[512];
} Document;

static Document documents[PANES];

static void release_job(DocumentJob *job) {
    if (!job)
        return;
    if (job->thread)
        SDL_WaitThread(job->thread, NULL);
    SDL_free(job->path);
    SDL_free(job->data);
    g_free(job->expected);
    g_free(job->etag);
    g_clear_error(&job->error);
    if (job->canvas)
        canvas_free(job->canvas);
    if (job->markdown)
        markdown_free(job->markdown);
    SDL_free(job);
}

static void close_document(Document *doc) {
    release_job(doc->job);
    if (doc->canvas)
        canvas_free(doc->canvas);
    if (doc->markdown)
        markdown_free(doc->markdown);
    g_free(doc->etag);
    *doc = (Document){0};
}

void documents_shutdown(void) {
    for (int i = 0; i < PANES; ++i)
        close_document(&documents[i]);
}

static void read_document(DocumentJob *job, GFile *file) {
    const size_t limit = (job->canvas ? 256u : 16u) << 20;
    GError **error = &job->error;
    // Check before opening to avoid blocking on FIFOs and devices.
    g_autoptr(GFileInfo) info = g_file_query_info(file, "standard::type,standard::size,etag::value",
                                                  G_FILE_QUERY_INFO_NONE, NULL, error);
    if (!info)
        return;
    if (g_file_info_get_file_type(info) != G_FILE_TYPE_REGULAR) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Choose a regular file");
        return;
    }
    goffset size = g_file_info_get_size(info);
    if (size < 0 || (guint64)size > limit) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Document exceeds %zu MiB", limit >> 20);
        return;
    }
    g_autoptr(GFileInputStream) in = g_file_read(file, NULL, error);
    if (!in)
        return;
    job->etag = g_strdup(g_file_info_get_etag(info));
    job->data = SDL_malloc(size + 1);
    if (!job->data) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot allocate document buffer");
        return;
    }
    if (!g_input_stream_read_all(G_INPUT_STREAM(in), job->data, size + 1, &job->size, NULL, error))
        return;
    if (job->size != (size_t)size) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "File changed while opening");
        return;
    }
    ((char *)job->data)[size] = 0;
    // Build the line index or decode the board before publishing. These
    // fresh documents have no renderer resources until their first frame.
    bool ok = job->canvas ? canvas_load(job->canvas, job->data, job->size)
                          : markdown_load(job->markdown, job->data, job->size);
    if (!ok)
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, SDL_GetError());
}

static void write_document(DocumentJob *job, GFile *file) {
    GError **error = &job->error;
    if (job->canvas) {
        job->data = job->export ? canvas_png(job->canvas, job->transparent, &job->size)
                                : canvas_save(job->canvas, &job->size);
        if (!job->data) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, SDL_GetError());
            return;
        }
    }
    if (job->expected) {
        // GIO compares the version observed on open/last save before replacing.
        g_file_replace_contents(file, job->data, job->size, job->expected, FALSE, G_FILE_CREATE_NONE,
                                &job->etag, NULL, error);
        return;
    }
    // Save As and exports always require a new name, even if the destination
    // was created by another process while the dialog was open.
    g_autoptr(GFileOutputStream) out = g_file_create(file, G_FILE_CREATE_NONE, NULL, error);
    if (!out)
        return;
    bool ok = g_output_stream_write_all(G_OUTPUT_STREAM(out), job->data, job->size, NULL, NULL, error);
    if (!g_output_stream_close(G_OUTPUT_STREAM(out), NULL, ok ? error : NULL) || !ok) {
        g_file_delete(file, NULL, NULL);
        return;
    }
    job->etag = g_file_output_stream_get_etag(out);
}

static int SDLCALL document_io(void *context) {
    DocumentJob *job = context;
    g_autoptr(GFile) file = g_file_new_for_path(job->path);
    if (job->load)
        read_document(job, file);
    else
        write_document(job, file);
    atomic_store(&job->done, true);
    return 0;
}

static bool fail_document(Document *doc, const char *message) {
    SDL_strlcpy(doc->error, message && *message ? message : "Document operation failed", sizeof doc->error);
    return false;
}

static bool start_io(Document *doc, SLICE(op), SLICE(path)) {
    if (doc->job)
        return fail_document(doc, "Document has a pending operation");
    if (IS(op, "save") && !doc->etag)
        return fail_document(doc, "Cannot verify the file version · use Save As");
    if (doc->canvas && canvas_busy(doc->canvas))
        return fail_document(doc, "Wait for images to finish loading");
    DocumentJob *job = SDL_calloc(1, sizeof *job);
    if (!job)
        return fail_document(doc, SDL_GetError());
    atomic_init(&job->done, false);
    job->path = copy_str(path, path_len);
    job->load = IS(op, "load");
    job->transparent = IS(op, "export-transparent");
    job->export = job->transparent || IS(op, "export");
    if (IS(op, "save"))
        job->expected = g_strdup(doc->etag);
    if (doc->canvas)
        job->canvas = job->load ? canvas_new() : canvas_snapshot(doc->canvas);
    else if (job->load)
        job->markdown = markdown_new();
    else {
        job->data = markdown_save(doc->markdown, &job->size);
        job->revision = markdown_revision(doc->markdown);
    }
    if (job->path && (job->canvas || job->markdown || job->data))
        job->thread = SDL_CreateThread(document_io, "document-io", job);
    if (!job->thread) {
        fail_document(doc, SDL_GetError());
        release_job(job);
        return false;
    }
    doc->job = job;
    doc->error[0] = 0;
    return true;
}

static bool finish_io(Document *doc) {
    DocumentJob *job = doc->job;
    doc->job = NULL;
    bool ok = job->error == NULL;
    if (job->error) {
        const char *message = job->error->message;
        if (g_error_matches(job->error, G_IO_ERROR, G_IO_ERROR_EXISTS))
            message = "File already exists · choose a new name";
        if (g_error_matches(job->error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG))
            message = "File changed on disk · use Save As";
        fail_document(doc, message);
    } else if (!job->export) {
        if (job->load) {
            if (job->canvas) {
                canvas_free(doc->canvas);
                doc->canvas = job->canvas;
                job->canvas = NULL;
                canvas_use_pen(doc->canvas);
            } else {
                markdown_free(doc->markdown);
                doc->markdown = job->markdown;
                job->markdown = NULL;
            }
        } else if (doc->canvas)
            canvas_saved_snapshot(doc->canvas, job->canvas);
        else
            markdown_saved_revision(doc->markdown, job->revision);
        g_free(doc->etag);
        doc->etag = g_steal_pointer(&job->etag);
        if (doc->markdown && !job->expected)
            markdown_path(doc->markdown, job->path);
    }
    release_job(job);
    return ok;
}

const char *document_info(uint64_t id, bool error) {
    if (id >= PANES)
        return "";
    Document *doc = &documents[id];
    if (error)
        return doc->error;
    if (doc->canvas)
        return canvas_status(doc->canvas);
    return doc->markdown ? markdown_status(doc->markdown) : "";
}

bool host_document(uint64_t id, SLICE(op), SLICE(path)) {
    if (id >= PANES)
        return false;
    Document *doc = &documents[id];
    if (IS(op, "close")) {
        close_document(doc);
        return true;
    }
    if (IS(op, "canvas") || IS(op, "markdown")) {
        if (doc->canvas || doc->markdown)
            return false;
        if (IS(op, "canvas")) {
            doc->canvas = canvas_new();
            if (doc->canvas)
                canvas_use_pen(doc->canvas);
        } else {
            doc->markdown = markdown_new();
            char *name = copy_str(path, path_len);
            if (name && doc->markdown)
                markdown_path(doc->markdown, name);
            SDL_free(name);
        }
        return doc->canvas || doc->markdown || fail_document(doc, "Could not create document");
    }
    if (!doc->canvas && !doc->markdown)
        return false;
    if (IS(op, "backdrop")) {
        if (doc->canvas)
            canvas_use_paper(doc->canvas);
        return true;
    }
    if (IS(op, "dirty"))
        return doc->canvas ? canvas_dirty(doc->canvas) : markdown_dirty(doc->markdown);
    if (IS(op, "busy"))
        return doc->job || (doc->canvas ? canvas_busy(doc->canvas) : markdown_busy(doc->markdown));
    bool export = doc->canvas && (IS(op, "export") || IS(op, "export-transparent"));
    if (!IS(op, "load") && !IS(op, "save") && !IS(op, "save-as") && !export)
        return fail_document(doc, "Unknown document operation");
    return path_len && !memchr(path, 0, path_len) && start_io(doc, op, op_len, path, path_len);
}

int host_document_tick(uint64_t id) {
    Document *doc = &documents[id];
    if (doc->job && atomic_load(&doc->job->done))
        return finish_io(doc) ? 2 : -1;
    return doc->canvas ? canvas_tick(doc->canvas) : markdown_tick(doc->markdown);
}

void host_document_draw(uint64_t id, const Rect *area, bool focus) {
    Document *doc = &documents[id];
    if (area->w <= 0 || area->h <= 0)
        return;
    if (doc->canvas)
        canvas_draw(doc->canvas, *area, focus);
    else
        markdown_draw(doc->markdown, *area, focus);
}

int host_document_cursor(uint64_t id, const Rect *area, const Input *e) {
    Document *doc = &documents[id];
    return doc->canvas ? canvas_cursor(doc->canvas, *area, e) : markdown_cursor(doc->markdown, *area, e);
}

bool host_document_event(uint64_t id, const Rect *area, int type, const Input *e, SLICE(value)) {
    Document *doc = &documents[id];
    if (doc->job && doc->job->load)
        return false;
    if (type == 6 && doc->canvas && canvas_inking(doc->canvas)) {
        const Input *points;
        int count = take_stroke_points(&points);
        for (int i = 0; i < count; i++) {
            Input sample = points[i];
            sample.mods = e->mods;
            canvas_event(doc->canvas, *area, 6, &sample, "");
        }
    }
    if (type == 3 && IS(value, "Ctrl+V") && (!doc->canvas || !canvas_writing(doc->canvas))) {
        const char *file = clipboard_file();
        const char *dot = file ? strrchr(file, '.') : NULL;
        if (dot && extension_in(dot + 1, WB_IMAGES) && strncmp(file, "mtp:/", 5)) {
            Input center = {.x = area->x + area->w / 2, .y = area->y + area->h / 2};
            return doc->canvas ? canvas_event(doc->canvas, *area, 22, &center, file)
                               : markdown_event(doc->markdown, *area, 22, &center, file);
        }
    }
    char *str = value_len ? copy_str(value, value_len) : NULL;
    const char *text = str ? str : "";
    bool changed = doc->canvas ? canvas_event(doc->canvas, *area, type, e, text)
                               : markdown_event(doc->markdown, *area, type, e, text);
    SDL_free(str);
    return changed;
}
