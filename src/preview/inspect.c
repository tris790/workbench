#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "platform/archive_locale.h"
#include <string.h>
#include "internal.h"
#include "core/filetypes.h"
#include "canvas/canvas.h"
#include <archive.h>
#include <archive_entry.h>
#include <poppler.h>
#ifdef WB_SVG
#include <librsvg/rsvg.h>
#endif
#include <math.h>

enum { LIST_LIMIT = 256, TEXT_LIMIT = 65536 };

static PreviewContent message(PreviewKind kind, const char *text) {
    // Only display data may be repaired. Never use it as a filesystem path.
    g_autofree char *valid = g_utf8_validate(text, -1, NULL) ? NULL : g_utf8_make_valid(text, -1);
    return (PreviewContent){.kind = kind, .text = SDL_strdup(valid ? valid : text)};
}

typedef struct {
    const PreviewRequest *request;
    unsigned count;
    size_t len;
    char text[TEXT_LIMIT + 1];
} Listing;

static bool add_name(Listing *list, const char *name) {
    size_t remaining = sizeof(list->text) - list->len;
    if (list->count++ == LIST_LIMIT || SDL_strlen(name) + 8 >= remaining) {
        SDL_strlcat(list->text, "…", sizeof(list->text));
        return false;
    }
    for (; *name; ++name)
        list->text[list->len++] = (unsigned char)*name < 32 ? ' ' : *name;
    list->text[list->len++] = '\n';
    return !obsolete(list->request);
}

static SDL_EnumerationResult SDLCALL child(void *data, const char *directory, const char *name) {
    (void)directory;
    return add_name(data, name) ? SDL_ENUM_CONTINUE : SDL_ENUM_SUCCESS;
}

typedef struct {
    const PreviewRequest *request;
    SDL_IOStream *io;
    Uint64 remaining;
    Uint8 buffer[32768];
} ArchiveReader;

static la_ssize_t read_block(struct archive *archive, void *data, const void **buffer) {
    (void)archive;
    ArchiveReader *reader = data;
    if (obsolete(reader->request) || !reader->remaining)
        return -1;
    *buffer = reader->buffer;
    size_t bytes = SDL_ReadIO(reader->io, reader->buffer, (size_t)SDL_min(reader->remaining, sizeof(reader->buffer)));
    reader->remaining -= bytes;
    return (la_ssize_t)bytes;
}

static la_int64_t skip_block(struct archive *archive, void *data, la_int64_t bytes) {
    (void)archive;
    ArchiveReader *reader = data;
    return SDL_SeekIO(reader->io, bytes, SDL_IO_SEEK_CUR) < 0 ? 0 : bytes;
}

static la_int64_t seek_block(struct archive *archive, void *data, la_int64_t offset, int origin) {
    (void)archive;
    ArchiveReader *reader = data;
    if (obsolete(reader->request)) return ARCHIVE_FATAL;
    SDL_IOWhence mode = origin == SEEK_SET ? SDL_IO_SEEK_SET :
                        origin == SEEK_CUR ? SDL_IO_SEEK_CUR : SDL_IO_SEEK_END;
    Sint64 position = SDL_SeekIO(reader->io, offset, mode);
    return position < 0 ? ARCHIVE_FATAL : position;
}

static PreviewContent archive_listing(const PreviewRequest *request, SDL_IOStream *io, const char *ext) {
    g_auto(ArchiveLocale) locale = archive_locale();
    struct archive *a = archive_read_new();
    if (!a) return message(FAILED, "Cannot read archive");
    // A libarchive build without the codec may offer an external program
    // and return ARCHIVE_WARN. Reject it before opening the input.
    int filter = extension_in(ext, "gz tgz") ? ARCHIVE_FILTER_GZIP :
                 extension_in(ext, "bz2 tbz tbz2") ? ARCHIVE_FILTER_BZIP2 :
                 extension_in(ext, "xz txz") ? ARCHIVE_FILTER_XZ :
                 extension_in(ext, "zst") ? ARCHIVE_FILTER_ZSTD : ARCHIVE_FILTER_NONE;
    if (archive_read_support_filter_by_code(a, filter) != ARCHIVE_OK) {
        archive_read_free(a);
        return message(FAILED, "Archive codec unavailable");
    }
    archive_read_set_seek_callback(a, seek_block);
    archive_read_support_format_tar(a);
    archive_read_support_format_zip(a);
    archive_read_support_format_7zip(a);
    archive_read_support_format_rar(a);
    archive_read_support_format_rar5(a);
    archive_read_support_format_cpio(a);
    ArchiveReader reader = {.request = request, .io = io, .remaining = 32u << 20};
    Listing list = {.request = request};
    int status = archive_read_open2(a, &reader, NULL, read_block, skip_block, NULL);
    if (status == ARCHIVE_OK) {
        struct archive_entry *entry;
        for (;;) {
            status = archive_read_next_header(a, &entry);
            if (status != ARCHIVE_OK && status != ARCHIVE_WARN) break;
            const char *name = archive_entry_pathname_utf8(entry);
            if (!name) name = archive_entry_pathname(entry);
            if (!add_name(&list, name ? name : "(unnamed)")) break;
            if (filter != ARCHIVE_FILTER_NONE &&
                archive_entry_size(entry) > (128 << 20) - archive_filter_bytes(a, 0)) {
                status = ARCHIVE_WARN;
                break;
            }
        }
    }
    archive_read_free(a);
    if (status < ARCHIVE_OK && !list.count) return message(FAILED, "Cannot read archive");
    if (status < ARCHIVE_OK) SDL_strlcat(list.text, "…", sizeof(list.text));
    return message(ARCHIVE, list.count ? list.text : "Empty archive");
}

static SDL_Surface *canvas(int width, int height, cairo_t **cr) {
    SDL_Surface *surface = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) return NULL;
    cairo_surface_t *image = cairo_image_surface_create_for_data(
        surface->pixels, CAIRO_FORMAT_ARGB32, width, height, surface->pitch);
    *cr = cairo_create(image);
    cairo_surface_destroy(image);
    return surface;
}

static PreviewContent pdf_page(const PreviewRequest *request) {
    GFile *file = g_file_new_for_path(request->path);
    GError *error = NULL;
    PopplerDocument *doc = poppler_document_new_from_gfile(file, NULL, NULL, &error);
    g_object_unref(file);
    if (!doc) {
        bool locked = g_error_matches(error, POPPLER_ERROR, POPPLER_ERROR_ENCRYPTED);
        g_clear_error(&error);
        return message(FAILED, locked ? "Password-protected PDF" : "Cannot open PDF");
    }
    int pages = poppler_document_get_n_pages(doc);
    PopplerPage *page = pages ? poppler_document_get_page(doc, SDL_min(request->page, pages-1)) : NULL;
    SDL_Surface *surface = NULL;
    if (page && !obsolete(request)) {
        double w, h;
        poppler_page_get_size(page, &w, &h);
        if (w >= 1 && h >= 1 && w <= 1e6 && h <= 1e6) {
            double scale = (request->thumbnail ? 48 : 1800) / SDL_max(w, h);
            cairo_t *cr;
            surface = canvas((int)ceil(w*scale), (int)ceil(h*scale), &cr);
            if (surface) {
                cairo_set_source_rgb(cr, 1, 1, 1);
                cairo_paint(cr);
                cairo_scale(cr, scale, scale);
                poppler_page_render(page, cr);
                cairo_destroy(cr);
            }
        }
    }
    if (page) g_object_unref(page);
    g_object_unref(doc);
    return surface ? (PreviewContent){.kind = PDF, .bitmap = surface, .pages = pages}
                   : message(FAILED, "Cannot render PDF");
}

#ifdef WB_SVG
static PreviewContent vector_image(const PreviewRequest *request, SDL_IOStream *io, Uint64 size) {
    if (!size || size > (8u << 20)) return message(FAILED, "SVG exceeds preview limit");
    Uint8 *data = SDL_malloc((size_t)size);
    RsvgHandle *svg = NULL;
    // No base URI, so linked files cannot be fetched during rendering.
    if (data && SDL_ReadIO(io, data, (size_t)size) == size)
        svg = rsvg_handle_new_from_data(data, (size_t)size, NULL);
    SDL_free(data);
    if (!svg) return message(FAILED, "Cannot read SVG");
    double w, h;
    if (!rsvg_handle_get_intrinsic_size_in_pixels(svg, &w, &h) ||
        !(w > 0 && h > 0 && w < 1e6 && h < 1e6))
        w = h = 512;
    double factor = (request->thumbnail ? 48 : 1600) / SDL_max(w, h);
    RsvgRectangle rect = {0, 0, ceil(w * factor), ceil(h * factor)};
    cairo_t *cr;
    SDL_Surface *surface = canvas((int)rect.width, (int)rect.height, &cr);
    if (surface) {
        bool ok = rsvg_handle_render_document(svg, cr, &rect, NULL);
        cairo_destroy(cr);
        if (!ok) {
            SDL_DestroySurface(surface);
            surface = NULL;
        } else {
            // Cairo writes premultiplied ARGB, SDL's default texture blend
            // mode expects straight alpha.
            for (int y = 0; y < surface->h; ++y) {
                Uint32 *row = (Uint32 *)((Uint8 *)surface->pixels + surface->pitch*y);
                for (int x = 0; x < surface->w; ++x) {
                    Uint32 color = row[x], alpha = color >> 24;
                    if (alpha && alpha < 255)
                        row[x] = (alpha << 24) | (((color >> 16 & 255) * 255 / alpha) << 16)
                             | (((color >> 8 & 255) * 255 / alpha) << 8) | ((color & 255) * 255 / alpha);
                }
            }
        }
    }
    g_object_unref(svg);
    return surface ? (PreviewContent){.kind = IMAGE, .bitmap = surface,
                                      .width = (int)ceil(w), .height = (int)ceil(h)}
                   : message(FAILED, "Cannot render SVG");
}
#endif

static PreviewContent file_excerpt(SDL_IOStream *io, Uint64 size) {
    char *buf = SDL_malloc(TEXT_LIMIT + 8);
    if (!buf) return message(FAILED, "Out of memory");
    size_t n = SDL_ReadIO(io, buf, TEXT_LIMIT);
    if (!n) {
        SDL_free(buf);
        return message(size ? FAILED : TEXT, size ? "Cannot read file" : "Empty file");
    }
    bool truncated = size > n;
    if (n >= 2 && (!SDL_memcmp(buf, "\xff\xfe", 2) || !SDL_memcmp(buf, "\xfe\xff", 2))) {
        gsize read, written;
        g_autofree char *converted = g_convert(buf + 2, n - 2, "UTF-8",
            buf[0] == (char)0xff ? "UTF-16LE" : "UTF-16BE", &read, &written, NULL);
        if (converted && (truncated || read == n - 2) && !memchr(converted, 0, written)) {
            SDL_free(buf);
            char *text = NULL;
            SDL_asprintf(&text, "%s%s", converted, truncated ? "\n…" : "");
            return (PreviewContent){.kind = TEXT, .text = text, .contents = true};
        }
    }
    bool binary = false;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)buf[i];
        if (c < 32 && c != '\r' && c != '\n' && c != '\t' && c != '\f') {
            binary = true;
            break;
        }
    }
    if (binary) {
        char description[1024];
        size_t len = (size_t)SDL_snprintf(description, sizeof(description),
                                          "Binary file\n%llu bytes\n\n", (unsigned long long)size);
        for (size_t i = 0; i < n && i < 128; ++i)
            len += (size_t)SDL_snprintf(description + len, sizeof(description)-len,
                                        "%02X%c", (unsigned char)buf[i], (i+1)%8 ? ' ' : '\n');
        SDL_free(buf);
        return message(BINARY, description);
    }
    if (truncated) {
        // A multibyte scalar ending exactly at the byte limit is complete.
        const char *last = g_utf8_find_prev_char(buf, buf + n);
        if (last && g_utf8_get_char_validated(last, buf + n - last) == (gunichar)-2)
            n = (size_t)(last - buf);
        SDL_memcpy(buf+n, "\n…", 4);
        n += 4;
    }
    buf[n] = 0;
    PreviewContent content = message(TEXT, buf + (g_str_has_prefix(buf, "\xef\xbb\xbf") ? 3 : 0));
    content.contents = true;
    SDL_free(buf);
    return content;
}

static PreviewContent board_preview(const PreviewRequest *request, SDL_IOStream *io, Uint64 size) {
    if (size < 8 || size > (256u << 20))
        return message(FAILED, "Invalid or oversized canvas");
    Uint8 *bytes = SDL_malloc(size);
    if (!bytes) return message(FAILED, "Cannot allocate canvas preview");
    size_t n = 0;
    while (n < size && !obsolete(request)) {
        size_t count = SDL_ReadIO(io, bytes + n, SDL_min(size - n, 256 * 1024));
        if (!count) break;
        n += count;
    }
    SDL_Surface *bitmap = n == size && !obsolete(request) ? canvas_preview(bytes, size) : NULL;
    SDL_free(bytes);
    if (!bitmap) return message(FAILED, "No canvas preview");
    return (PreviewContent){.kind = IMAGE, .bitmap = bitmap, .width = bitmap->w, .height = bitmap->h};
}

PreviewContent preview_decode(const PreviewRequest *request) {
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(request->path, &info)) return message(FAILED, "File unavailable");
    if (info.type == SDL_PATHTYPE_DIRECTORY && !request->thumbnail) {
        Listing list = {.request = request};
        if (!SDL_EnumerateDirectory(request->path, child, &list))
            return message(FAILED, "Cannot list folder");
        return message(FOLDER, list.count ? list.text : "Empty folder");
    }
    if (obsolete(request)) return (PreviewContent){0};
    if (info.type != SDL_PATHTYPE_FILE) return message(FAILED, "Preview unavailable");

    const char *ext = SDL_strrchr(request->path, '.');
    ext = ext ? ext + 1 : "";
    if (extension_in(ext, "pdf")) return pdf_page(request);
    if (extension_in(ext, WB_IMAGES) && !extension_in(ext, "svg"))
        return preview_media(request, true);
    if (extension_in(ext, WB_VIDEO) || extension_in(ext, WB_AUDIO))
        return preview_media(request, false);

    SDL_IOStream *io = SDL_IOFromFile(request->path, "rb");
    if (!io) return message(FAILED, "Cannot open file");
    PreviewContent content;
#ifdef WB_SVG
    if (extension_in(ext, "svg"))
        content = vector_image(request, io, info.size);
    else
#endif
    if (request->thumbnail)
        content = (PreviewContent){0};
    else if (extension_in(ext, "wbc"))
        content = board_preview(request, io, info.size);
    else if (extension_in(ext, WB_ARCHIVES))
        content = archive_listing(request, io, ext);
    else
        content = file_excerpt(io, info.size);
    SDL_CloseIO(io);
    return content;
}
