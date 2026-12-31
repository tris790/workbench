#include "internal.h"
#include "core/filetypes.h"
#include "platform/clipboard.h"
#include "preview/internal.h"
#include <glib.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>

// WBC1 is entirely little-endian. Header (magic, u32 count), then records:
// u32 tag, u32 RGB, 5 binary64s (weight, x1,y1,x2,y2), u32 length,
// and exactly 'length' bytes of UTF-8, PNG, or binary64 x,y pen samples.
// The tag holds the kind in bits 0–7, fill in bit 8 and the shape label's
// palette index in bits 9–11. Zero gives older boards the default light text.
// Bits 12–18 hold the object's transparency in percent, below 100.
// Bit 19 marks a shape label with a custom color, stored as a u32 RGB
// before the rest of the payload.
// A final u32, 0xff000000 | RGB, holds the background. Transparent boards omit it.
// Arrows optionally carry two u32 anchors: (one-based record << 2) | side.
// Zero leaves the corresponding endpoint free. Legacy arrows have no payload.
// Labeled rectangles and ellipses carry a binary64 text scale and UTF-8 text.
// Camera and undo history stay local. Files never refer to external resources.
static bool number(SDL_IOStream *io, double n) {
    Uint64 bits;
    memcpy(&bits, &n, sizeof bits);
    return SDL_WriteU64LE(io, bits);
}
static double read_number(SDL_IOStream *io) {
    Uint64 bits;
    double n;
    if (!SDL_ReadU64LE(io, &bits))
        return NAN;
    memcpy(&n, &bits, sizeof n);
    return isfinite(n) && fabs(n) <= 1e15 ? n : NAN;
}
static bool write_record(SDL_IOStream *io, const Shape *s) {
    Payload *d = s->data;
    Uint32 tag = s->kind | (s->filled ? 256 : 0) | (s->label_swatch << 9) | (s->clear << 12) |
                 (s->label_ink ? 1u << 19 : 0);
    if (!SDL_WriteU32LE(io, tag) || !SDL_WriteU32LE(io, s->color) || !number(io, s->weight) ||
        !number(io, s->a.x) || !number(io, s->a.y) || !number(io, s->b.x) || !number(io, s->b.y) ||
        !SDL_WriteU32LE(io, (Uint32)(record_bytes(s) - 52)))
        return false;
    if (connected(s))
        return SDL_WriteU32LE(io, (Uint32)s->from) && SDL_WriteU32LE(io, (Uint32)s->to);
    if (!d)
        return true;
    if (s->label_ink && !SDL_WriteU32LE(io, s->label_ink & 0xffffff))
        return false;
    if (label_container(s) && !number(io, s->label_scale))
        return false;
    if (s->kind != PEN)
        return SDL_WriteIO(io, d->text ? d->text : d->png, d->bytes) == d->bytes;
    for (unsigned i = 0; i < d->count; ++i)
        if (!number(io, d->points[i].x) || !number(io, d->points[i].y))
            return false;
    return true;
}
static void *serialize(const Shape *items, const int *indices, int count, Uint32 paper, size_t bytes,
                       size_t *size) {
    *size = 0;
    void *data = SDL_malloc(bytes);
    if (!data)
        return NULL;
    SDL_IOStream *io = SDL_IOFromMem(data, bytes);
    bool ok = io && SDL_WriteIO(io, "WBC1", 4) == 4 && SDL_WriteU32LE(io, count);
    for (int i = 0; ok && i < count; ++i) {
        Shape s = items[indices ? indices[i] : i];
        s.from = board_local_link(items, indices, count, s.from, 0);
        s.to = board_local_link(items, indices, count, s.to, 0);
        ok = write_record(io, &s);
    }
    // Deleted targets and targets outside the copied subset are omitted.
    if (ok && paper)
        ok = SDL_WriteU32LE(io, paper);
    Sint64 written = io ? SDL_TellIO(io) : -1;
    if (io)
        SDL_CloseIO(io);
    if (!ok || written < 0) {
        SDL_free(data);
        return NULL;
    }
    *size = (size_t)written;
    return data;
}

void *canvas_save(Canvas *c, size_t *size) {
    board_finish(c);
    return serialize(c->items, NULL, c->count, c->paper, c->bytes, size);
}

static cairo_status_t read_png(void *ctx, unsigned char *out, unsigned n) {
    return SDL_ReadIO(ctx, out, n) == n ? CAIRO_STATUS_SUCCESS : CAIRO_STATUS_READ_ERROR;
}
static bool read_photo(Payload *d, size_t remaining) {
    SDL_IOStream *io = SDL_IOFromConstMem(d->png, d->bytes);
    if (!io)
        return false;
    Uint32 w, h;
    unsigned char header[16];
    bool ok = SDL_ReadIO(io, header, sizeof header) == sizeof header &&
              !memcmp(header, "\211PNG\r\n\032\n\0\0\0\rIHDR", 16) && SDL_ReadU32BE(io, &w) &&
              SDL_ReadU32BE(io, &h) && w && h && w <= 16384 && h <= 16384 &&
              (Uint64)w * h <= SDL_min(16000000, remaining) && SDL_SeekIO(io, 0, SDL_IO_SEEK_SET) == 0;
    if (ok) {
        d->image = cairo_image_surface_create_from_png_stream(read_png, io);
        ok = !cairo_surface_status(d->image);
    }
    SDL_CloseIO(io);
    return ok;
}

static bool read_record(Canvas *c, SDL_IOStream *io, Shape *s) {
    Uint32 tag, bytes;
    if (!SDL_ReadU32LE(io, &tag) || tag >> 20 || (tag >> 12 & 127) >= 100 || !SDL_ReadU32LE(io, &s->color) ||
        s->color > 0xffffff)
        return false;
    s->kind = tag & 255;
    s->filled = (tag & 256) != 0;
    s->label_swatch = tag >> 9 & (N_COLORS - 1);
    s->clear = tag >> 12 & 127;
    bool custom = tag >> 19;
    s->weight = read_number(io);
    s->a.x = read_number(io);
    s->a.y = read_number(io);
    s->b.x = read_number(io);
    s->b.y = read_number(io);
    if (!(s->weight > 0) || !isfinite(s->a.x + s->a.y + s->b.x + s->b.y) || !SDL_ReadU32LE(io, &bytes) ||
        bytes > SDL_GetIOSize(io) - SDL_TellIO(io))
        return false;
    if ((s->label_swatch || custom) && (!label_container(s) || !bytes))
        return false;
    if (custom) {
        Uint32 rgb;
        if (s->label_swatch || bytes < 4 || !SDL_ReadU32LE(io, &rgb) || rgb > 0xffffff)
            return false;
        s->label_ink = OPAQUE | rgb;
        bytes -= 4;
        if (!bytes)
            return false;
    }
    if (s->kind == ARROW && bytes == 8) {
        Uint32 from, to;
        if (!SDL_ReadU32LE(io, &from) || !SDL_ReadU32LE(io, &to) || !(from || to))
            return false;
        s->from = from;
        s->to = to;
        return true;
    }
    if (label_container(s) && bytes) {
        if (bytes <= 8 || bytes > MAX_LABEL + 8)
            return false;
        s->label_scale = read_number(io);
        if (!(s->label_scale > 0))
            return false;
        bytes -= 8;
    } else if (s->kind >= BOX && s->kind <= ARROW)
        return bytes == 0;
    if (!bytes || (!label_container(s) && s->kind != LABEL && s->kind != PEN && s->kind != PHOTO))
        return false;
    Payload *d = s->data = SDL_calloc(1, sizeof(Payload));
    if (!d)
        return false;
    d->refs = 1;
    d->bytes = bytes;
    if (s->kind == PEN) {
        if (bytes % 16 || bytes / 16 > MAX_POINTS)
            return false;
        d->count = bytes / 16;
        d->points = SDL_malloc(bytes);
        if (!d->points)
            return false;
        Point lo = {INFINITY, INFINITY}, hi = {-INFINITY, -INFINITY};
        for (unsigned i = 0; i < d->count; ++i) {
            double x = read_number(io), y = read_number(io);
            if (!isfinite(x + y))
                return false;
            d->points[i] = (Point){x, y};
            lo.x = fmin(lo.x, x);
            lo.y = fmin(lo.y, y);
            hi.x = fmax(hi.x, x);
            hi.y = fmax(hi.y, y);
        }
        d->bounds = (Box){lo.x, lo.y, hi.x - lo.x, hi.y - lo.y};
        return true;
    }
    if (!label_container(s) && (s->a.x >= s->b.x || s->a.y >= s->b.y))
        return false;
    if (s->kind == LABEL || label_container(s)) {
        if (bytes > MAX_LABEL)
            return false;
        d->text = SDL_calloc(bytes + 1, 1);
        if (!d->text || SDL_ReadIO(io, d->text, bytes) != bytes || !g_utf8_validate(d->text, bytes, NULL))
            return false;
        board_label(d, label_container(s));
        return true;
    }
    d->png = SDL_malloc(bytes);
    return d->png && SDL_ReadIO(io, d->png, bytes) == bytes && read_photo(d, MAX_PIXELS - c->pixels);
}

bool canvas_load(Canvas *c, const void *data, size_t size) {
    if (c->items || !data || size < 8 || size > MAX_BYTES || memcmp(data, "WBC1", 4))
        return SDL_SetError("Invalid or oversized canvas");
    SDL_IOStream *io = SDL_IOFromConstMem((const Uint8 *)data + 4, size - 4);
    Uint32 count;
    bool ok = io && SDL_ReadU32LE(io, &count) && count <= MAX_OBJECTS && count <= (size - 8) / 52;
    if (ok && count)
        ok = board_reserve(c, count);
    while (ok && (unsigned)c->count < count) {
        Shape *s = c->items + c->count++;
        *s = (Shape){.id = c->count};
        ok = read_record(c, io, s);
        if (ok) {
            c->bound += connected(s);
            c->pixels += image_pixels(s);
            c->paths += path_bytes(s);
            ok = c->paths <= (128u << 20);
        }
    }
    if (ok && SDL_GetIOSize(io) - SDL_TellIO(io) == 4)
        ok = SDL_ReadU32LE(io, &c->paper) && c->paper >= OPAQUE;
    if (ok)
        ok = SDL_TellIO(io) == SDL_GetIOSize(io) && board_resolve_links(c, true);
    if (io)
        SDL_CloseIO(io);
    if (!ok) {
        for (int i = 0; i < c->count; ++i)
            board_release(c->items + i);
        SDL_free(c->items);
        c->items = NULL;
        SDL_free(c->picks);
        c->picks = NULL;
        c->capacity = 0;
        c->paper = 0;
        c->bound = c->count = c->pixels = c->paths = 0;
        return SDL_SetError("Damaged or unsupported canvas");
    }
    c->next_id = c->count;
    c->bytes = size;
    c->fit_on_open = c->count > 0;
    return true;
}

static cairo_status_t write_png(void *ctx, const unsigned char *data, unsigned n) {
    return SDL_WriteIO(ctx, data, n) == n ? CAIRO_STATUS_SUCCESS : CAIRO_STATUS_WRITE_ERROR;
}

void *board_encode(cairo_surface_t *surface, size_t *size) {
    *size = 0;
    SDL_IOStream *io = SDL_IOFromDynamicMem();
    if (!io)
        return NULL;
    SDL_PropertiesID props = SDL_GetIOProperties(io);
    SDL_SetNumberProperty(props, SDL_PROP_IOSTREAM_DYNAMIC_CHUNKSIZE_NUMBER, 65536);
    void *data = NULL;
    if (!cairo_surface_write_to_png_stream(surface, write_png, io)) {
        *size = (size_t)SDL_GetIOSize(io);
        data = SDL_GetPointerProperty(props, SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, NULL);
        SDL_SetPointerProperty(props, SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, NULL);
    } else
        SDL_SetError("Could not encode canvas image");
    SDL_CloseIO(io);
    return data;
}

// Clipboard content is self-contained so closing the source pane or undoing
// a change cannot invalidate a recipient's pending request. Canvases take the
// editable objects. Other apps take a PNG, rendered only when first requested.
static const char *object_mime = "application/x-workbench-canvas";
typedef struct {
    void *object, *png;
    size_t bytes, png_bytes;
    Canvas *selection;
} Clipboard;
static const void *picture(Clipboard *cb, size_t *size) {
    // A lone image keeps its original pixels and transparency.
    const Shape *s = cb->selection->items;
    bool lone = cb->selection->count == 1 && s->kind == PHOTO;
    if (lone && !s->clear) {
        *size = s->data->bytes;
        return s->data->png;
    }
    // Requests run on the UI thread, so stay well below the export size.
    if (!cb->png)
        cb->png = board_png(cb->selection, 1664, lone, &cb->png_bytes);
    *size = cb->png_bytes;
    return cb->png;
}
#ifdef _WIN32
// SDL offers PNG only under its registered name. Browsers and many other apps
// see no image without a standard bitmap. SDL requests the PNG while it holds
// the clipboard open, so adding the bitmap here belongs to the same copy.
// Doing it later would look like another app's copy and discard the objects.
static void add_bitmap(const void *png, size_t size) {
    SDL_IOStream *io = png ? SDL_IOFromConstMem(png, size) : NULL;
    if (!io)
        return;
    cairo_surface_t *image = cairo_image_surface_create_from_png_stream(read_png, io);
    SDL_CloseIO(io);
    if (!cairo_surface_status(image)) {
        // Bitmaps have no dependable transparency, so blend it into white.
        int w = cairo_image_surface_get_width(image), h = cairo_image_surface_get_height(image);
        cairo_surface_t *flat = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
        cairo_t *cr = cairo_create(flat);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_paint(cr);
        cairo_set_source_surface(cr, image, 0, 0);
        cairo_paint(cr);
        bool ok = !cairo_status(cr);
        cairo_destroy(cr);
        cairo_surface_flush(flat);
        if (ok)
            clipboard_add_bitmap((const uint32_t *)cairo_image_surface_get_data(flat), w, h,
                                 cairo_image_surface_get_stride(flat));
        cairo_surface_destroy(flat);
    }
    cairo_surface_destroy(image);
}
#endif
static const void *SDLCALL offer(void *context, const char *type, size_t *size) {
    Clipboard *cb = context;
    *size = 0;
    if (!type)
        return NULL;
    if (!strcmp(type, object_mime)) {
        *size = cb->bytes;
        return cb->object;
    }
    const void *png = picture(cb, size);
#ifdef _WIN32
    add_bitmap(png, *size);
#endif
    return png;
}
static void SDLCALL clear_clipboard(void *context) {
    Clipboard *cb = context;
    canvas_free(cb->selection);
    SDL_free(cb->object);
    SDL_free(cb->png);
    SDL_free(cb);
}
bool board_copy(const Canvas *c) {
    Clipboard *cb = SDL_calloc(1, sizeof *cb);
    if (!cb)
        return false;
    size_t bytes = 8;
    for (int i = 0; i < c->picked; ++i)
        bytes += record_bytes(c->items + c->picks[i]);
    cb->object = serialize(c->items, c->picks, c->picked, 0, bytes, &cb->bytes);
    cb->selection = board_selection(c);
    if (!cb->object || !cb->selection) {
        clear_clipboard(cb);
        return false;
    }
    // SDL owns the content from here on, even if the platform rejects it.
    const char *types[] = {object_mime, "image/png"};
    return SDL_SetClipboardData(offer, clear_clipboard, cb, types, 2);
}

// Imports run serially on a worker per busy pane. Only decoded results cross
// back into the undo stack. File imports use the previewer's local-only reader.
struct Import {
    Import *next;
    char *file;
    void *data;
    size_t bytes;
    enum AVCodecID codec;
    Point at;
    double zoom, edge;
    SDL_AtomicU32 cancel;
    SDL_AtomicInt done;
    SDL_Thread *thread;
    Shape shape;
    Canvas *copy;
};

static cairo_surface_t *decode(const Import *in) {
    cairo_surface_t *surface = NULL;
    const AVCodec *codec = avcodec_find_decoder(in->codec);
    AVCodecContext *ctx = codec ? avcodec_alloc_context3(codec) : NULL;
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    if (!ctx || !packet || !frame)
        goto done;
    ctx->thread_count = 1;
    ctx->max_pixels = 16000000;
    if (avcodec_open2(ctx, codec, NULL) < 0 || av_new_packet(packet, (int)in->bytes) < 0)
        goto done;
    memcpy(packet->data, in->data, in->bytes);
    if (avcodec_send_packet(ctx, packet) < 0 || avcodec_receive_frame(ctx, frame) < 0)
        goto done;
    int w = frame->width, h = frame->height;
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || (Uint64)w * h > 16000000)
        goto done;
    struct SwsContext *scaler =
        sws_getContext(w, h, frame->format, w, h, AV_PIX_FMT_BGRA, SWS_POINT, NULL, NULL, NULL);
    if (!scaler)
        goto done;
    surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    Uint8 *pixels[4] = {cairo_image_surface_get_data(surface)};
    int pitches[4] = {cairo_image_surface_get_stride(surface)};
    if (!pixels[0] ||
        sws_scale(scaler, (const Uint8 *const *)frame->data, frame->linesize, 0, h, pixels, pitches) != h) {
        cairo_surface_destroy(surface);
        surface = NULL;
    }
    sws_freeContext(scaler);
done:
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&ctx);
    return surface;
}

static cairo_surface_t *from_file(Import *in) {
    PreviewRequest request = {.path = in->file, .detail = true, .generation = &in->cancel};
    PreviewContent result = preview_decode(&request);
    cairo_surface_t *surface = NULL;
    if (result.kind == IMAGE && result.bitmap) {
        int w = result.bitmap->w, h = result.bitmap->h;
        surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
        if (cairo_surface_status(surface) ||
            !SDL_ConvertPixels(w, h, result.bitmap->format, result.bitmap->pixels, result.bitmap->pitch,
                               SDL_PIXELFORMAT_ARGB8888, cairo_image_surface_get_data(surface),
                               cairo_image_surface_get_stride(surface))) {
            cairo_surface_destroy(surface);
            surface = NULL;
        }
    }
    discard_content(&result);
    return surface;
}

static int SDLCALL import_image(void *user) {
    Import *in = user;
    if (!in->file && in->codec == AV_CODEC_ID_NONE) {
        Canvas *copy = in->copy = canvas_new();
        if (copy && canvas_load(copy, in->data, in->bytes) && copy->count) {
            Box bounds = board_bounds(copy);
            double dx = in->at.x - (bounds.x + bounds.w * .5);
            double dy = in->at.y - (bounds.y + bounds.h * .5);
            if (fabs(dx) + fabs(dy) < .1 / in->zoom)
                dx = dy = 18 / in->zoom;
            for (int i = 0; i < copy->count; ++i)
                translate_shape(copy->items + i, dx, dy);
        }
    } else {
        cairo_surface_t *surface = in->file ? from_file(in) : decode(in);
        if (surface) {
            int w = cairo_image_surface_get_width(surface), h = cairo_image_surface_get_height(surface);
            Uint8 *pixels = cairo_image_surface_get_data(surface);
            int pitch = cairo_image_surface_get_stride(surface);
            Payload *d = SDL_calloc(1, sizeof(Payload));
            if (d && SDL_PremultiplyAlpha(w, h, SDL_PIXELFORMAT_ARGB8888, pixels, pitch,
                                          SDL_PIXELFORMAT_ARGB8888, pixels, pitch, false)) {
                cairo_surface_mark_dirty(surface);
                d->png = board_encode(surface, &d->bytes);
            }
            if (d && d->png) {
                d->refs = 1;
                d->image = surface;
                double half = fmin(1, in->edge / SDL_max(w, h)) / (2 * in->zoom);
                Point a = {in->at.x - w * half, in->at.y - h * half};
                Point b = {in->at.x + w * half, in->at.y + h * half};
                in->shape = (Shape){.kind = PHOTO, .a = a, .b = b, .data = d, .weight = 1};
            } else {
                SDL_free(d);
                cairo_surface_destroy(surface);
            }
        }
    }
    SDL_SetAtomicInt(&in->done, 1);
    return 0;
}

static void start(Import *in) {
    in->thread = SDL_CreateThread(import_image, "canvas-image", in);
    if (!in->thread)
        SDL_SetAtomicInt(&in->done, 1);
}
static void release_import(Import *in) {
    if (in->thread)
        SDL_WaitThread(in->thread, NULL);
    SDL_free(in->data);
    SDL_free(in->file);
    canvas_free(in->copy);
    board_release(&in->shape);
    SDL_free(in);
}
void board_cancel_imports(Canvas *c) {
    while (c->imports) {
        Import *in = c->imports;
        c->imports = in->next;
        SDL_SetAtomicU32(&in->cancel, 1);
        release_import(in);
    }
}
bool board_import_tick(Canvas *c) {
    Import *in = c->imports;
    if (!in || c->action != IDLE || !SDL_GetAtomicInt(&in->done))
        return false;
    c->imports = in->next;
    if (in->copy && in->copy->count)
        board_insert(c, in->copy->items, in->copy->count);
    else if (in->shape.kind)
        board_insert(c, &in->shape, 1);
    else
        board_message(c, "Unsupported or oversized clipboard data or image");
    release_import(in);
    if (c->imports)
        start(c->imports);
    return true;
}

static bool image_path(Import *in, const char *file) {
    const char *ext = strrchr(file, '.');
    if (!ext || !extension_in(ext + 1, WB_IMAGES))
        return false;
    in->file = SDL_strdup(file);
    return in->file != NULL;
}

static bool clipboard(Import *in) {
    const char *types[] = {object_mime, "image/png", "image/jpeg", "image/webp", "image/bmp"};
    const enum AVCodecID codecs[] = {AV_CODEC_ID_NONE, AV_CODEC_ID_PNG, AV_CODEC_ID_MJPEG, AV_CODEC_ID_WEBP,
                                     AV_CODEC_ID_BMP};
    for (unsigned i = 0; i < SDL_arraysize(types); ++i) {
        if (SDL_HasClipboardData(types[i])) {
            in->data = SDL_GetClipboardData(types[i], &in->bytes);
            if (!in->data)
                continue;
            in->codec = codecs[i];
            return in->bytes && in->bytes <= MAX_BYTES;
        }
    }
    size_t length;
    char *s = SDL_HasClipboardData("text/uri-list") ? SDL_GetClipboardData("text/uri-list", &length)
                                                    : SDL_GetClipboardText();
    if (!s)
        return false;
    s[strcspn(s, "\r\n")] = 0;
    g_autofree char *local = g_filename_from_uri(s, NULL, NULL);
    bool ok = (local || g_path_is_absolute(s)) && image_path(in, local ? local : s);
    SDL_free(s);
    return ok;
}

bool board_paste(Canvas *c, const char *file, Point at) {
    Import **slot = &c->imports;
    int queued = 0;
    while (*slot) {
        ++queued;
        slot = &(*slot)->next;
    }
    if (queued >= 16 || (queued && !file)) {
        board_message(c, "Finish importing images first");
        return true;
    }
    Import *in = SDL_calloc(1, sizeof *in);
    if (!in)
        return false;
    if (!(file ? image_path(in, file) : clipboard(in))) {
        board_message(c, file ? "Drop an image file" : "Copy an image to paste");
        release_import(in);
        return false;
    }
    c->status = NULL;
    in->zoom = c->zoom;
    in->edge = fmax(64, fmin(c->width, c->height) * .7);
    in->at = (Point){at.x + queued * 16 / c->zoom, at.y + queued * 16 / c->zoom};
    *slot = in;
    if (!queued)
        start(in);
    return true;
}
