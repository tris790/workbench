#include "internal.h"
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include <math.h>

// The application owns the input. No network, playlists, image sequences,
// secondary resources, external subtitles or user-supplied FFmpeg options.
typedef struct {
    const PreviewRequest *request;
    SDL_IOStream *file;
    AVIOContext *io;
    AVFormatContext *format;
    AVCodecContext *video, *audio;
    int video_index, audio_index;
    struct SwsContext *scaler;
    struct SwrContext *resampler;
    SDL_AudioStream *output;
    AVFrame *frame, *samples;
    AVPacket *packet;
    bool image, started;
    double start, duration, position, last_notice;
    Uint64 clock, read_budget;
    struct { double timestamp; SDL_Surface *surface; } queue[4];
    size_t queued;
} Player;

static int cancelled(void *data) {
    return obsolete(((Player *)data)->request);
}

static int read_bytes(void *data, uint8_t *buf, int bytes) {
    Player *p = data;
    if (cancelled(p) || !p->read_budget) return AVERROR_EXIT;
    size_t n = SDL_ReadIO(p->file, buf, (size_t)SDL_min((Uint64)bytes, p->read_budget));
    p->read_budget -= n;
    return n ? (int)n : AVERROR_EOF;
}

static int64_t seek_bytes(void *data, int64_t offset, int whence) {
    Player *p = data;
    if (cancelled(p)) return AVERROR_EXIT;
    if (whence & AVSEEK_SIZE) return SDL_GetIOSize(p->file);
    switch (whence & ~AVSEEK_FORCE) {
        case SEEK_SET: return SDL_SeekIO(p->file, offset, SDL_IO_SEEK_SET);
        case SEEK_CUR: return SDL_SeekIO(p->file, offset, SDL_IO_SEEK_CUR);
        case SEEK_END: return SDL_SeekIO(p->file, offset, SDL_IO_SEEK_END);
        default: return AVERROR(EINVAL);
    }
}

static int deny_open(AVFormatContext *format, AVIOContext **io, const char *url,
                     int flags, AVDictionary **options) {
    (void)format; (void)io; (void)url; (void)flags; (void)options;
    return AVERROR(EACCES);
}

static AVCodecContext *decoder(Player *p, int index) {
    if (index < 0) return NULL;
    AVCodecParameters *params = p->format->streams[index]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(params->codec_id);
    if (!codec) return NULL;
    AVCodecContext *c = avcodec_alloc_context3(codec);
    if (!c) return NULL;
    if (avcodec_parameters_to_context(c, params) < 0) goto failed;
    c->pkt_timebase = p->format->streams[index]->time_base;
    c->max_pixels = p->image ? 64000000 : 17000000;
    c->max_samples = 1 << 20;
    c->thread_count = p->request->thumbnail ? 1 : 2;
    if (p->request->thumbnail && params->codec_id == AV_CODEC_ID_MJPEG)
        c->lowres = SDL_min(3, codec->max_lowres);
    if (avcodec_open2(c, codec, NULL) >= 0) return c;
failed:
    avcodec_free_context(&c);
    return NULL;
}

static bool open_player(Player *p) {
    p->file = SDL_IOFromFile(p->request->path, "rb");
    if (!p->file) return false;
    uint8_t *buffer = av_malloc(32768);
    if (!buffer) return false;
    p->io = avio_alloc_context(buffer, 32768, 0, p, read_bytes, NULL, seek_bytes);
    if (!p->io) { av_free(buffer); return false; }
    AVFormatContext *f = p->format = avformat_alloc_context();
    if (!f) return false;
    f->pb = p->io;
    f->flags |= AVFMT_FLAG_CUSTOM_IO;
    f->io_open = deny_open;
    f->interrupt_callback = (AVIOInterruptCB){cancelled, p};
    f->max_streams = 64;
    f->probesize = 2 << 20;
    f->max_analyze_duration = AV_TIME_BASE;
    f->format_whitelist = av_strdup("png_pipe,jpeg_pipe,jpegls_pipe,gif,webp_pipe,bmp_pipe,"
        "ico,tiff_pipe,avif,heif,jpegxl_pipe,targa_pipe,psd_pipe,ppm_pipe,pgm_pipe,pbm_pipe,"
        "apng,mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,avi,mpeg,mpegts,mpegvideo,flv,asf,"
        "mp3,aac,flac,ogg,wav,aiff,caf");
    if (!f->format_whitelist || avformat_open_input(&p->format, "", NULL, NULL) < 0) return false;
    if (!p->image) {
        unsigned count = f->nb_streams;
        AVDictionary *limits[64] = {0};
        if (count > SDL_arraysize(limits)) return false;
        for (unsigned i = 0; i < count; ++i) {
            av_dict_set(&limits[i], "threads", "1", 0);
            av_dict_set(&limits[i], "max_pixels", "17000000", 0);
        }
        avformat_find_stream_info(f, limits);
        for (unsigned i = 0; i < count; ++i) av_dict_free(&limits[i]);
    }
    if (cancelled(p)) return false;
    p->video_index = av_find_best_stream(f, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (p->video_index >= 0 && (f->streams[p->video_index]->disposition & AV_DISPOSITION_ATTACHED_PIC))
        p->video_index = -1;
    p->video = decoder(p, p->video_index);
    p->audio_index = p->image ? -1 : av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    p->audio = decoder(p, p->audio_index);
    if (!p->video && !p->audio) return false;
    if (f->duration > 0) p->duration = (double)f->duration / AV_TIME_BASE;
    if (f->start_time != AV_NOPTS_VALUE) p->start = (double)f->start_time / AV_TIME_BASE;
    if (p->position > 0) {
        double timestamp = (p->start + p->position) * AV_TIME_BASE;
        if (timestamp >= (double)INT64_MAX || timestamp <= (double)INT64_MIN ||
            av_seek_frame(f, -1, (int64_t)timestamp, AVSEEK_FLAG_BACKWARD) < 0)
            return false;
    }
    p->frame = av_frame_alloc();
    p->packet = av_packet_alloc();
    return p->frame && p->packet;
}

static void close_player(Player *p) {
    if (p->output) SDL_DestroyAudioStream(p->output);
    for (size_t i = 0; i < p->queued; ++i) SDL_DestroySurface(p->queue[i].surface);
    av_frame_free(&p->frame);
    av_frame_free(&p->samples);
    av_packet_free(&p->packet);
    avcodec_free_context(&p->audio);
    avcodec_free_context(&p->video);
    swr_free(&p->resampler);
    sws_freeContext(p->scaler);
    avformat_close_input(&p->format);
    if (p->io) {
        av_freep(&p->io->buffer);
        avio_context_free(&p->io);
    }
    if (p->file) SDL_CloseIO(p->file);
}

static int orientation(Player *p) {
    AVFrameSideData *matrix = av_frame_get_side_data(p->frame, AV_FRAME_DATA_DISPLAYMATRIX);
    const int32_t *data = matrix && matrix->size >= 36 ? (const int32_t *)matrix->data : NULL;
#if LIBAVCODEC_VERSION_MAJOR >= 61
    if (!data) {
        AVCodecParameters *params = p->format->streams[p->video_index]->codecpar;
        const AVPacketSideData *side = av_packet_side_data_get(
            params->coded_side_data, params->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
        if (side && side->size >= 36) data = (const int32_t *)side->data;
    }
#endif
    if (!data) return 0;
    double angle = av_display_rotation_get(data);
    return isfinite(angle) ? (4 - (int)round(angle / 90)) % 4 : 0;
}

static SDL_Surface *picture(Player *p, int *width, int *height) {
    AVFrame *frame = p->frame;
    int rotation = orientation(p);
    int w = frame->width, h = frame->height;
    if (w <= 0 || h <= 0) return NULL;
    *width = rotation % 2 ? h : w;
    *height = rotation % 2 ? w : h;
    int edge = p->request->thumbnail ? 48 : p->image ? (p->request->detail ? 8192 : 1600) : 1440;
    double factor = fmin(1, (double)edge / SDL_max(w,h));
    if (p->image) factor = fmin(factor, sqrt(16000000.0 / w / h));
    w = SDL_max(1, (int)round(w*factor));
    h = SDL_max(1, (int)round(h*factor));
    p->scaler = sws_getCachedContext(p->scaler, frame->width, frame->height,
        (enum AVPixelFormat)frame->format, w, h, AV_PIX_FMT_BGRA,
        p->image ? SWS_AREA : SWS_BILINEAR, NULL, NULL, NULL);
    if (!p->scaler) return NULL;
    SDL_Surface *bitmap = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_BGRA32);
    if (!bitmap) return NULL;
    uint8_t *pixels[4] = {bitmap->pixels};
    int pitches[4] = {bitmap->pitch};
    if (sws_scale(p->scaler, (const uint8_t *const *)frame->data, frame->linesize,
                  0, frame->height, pixels, pitches) <= 0) {
        SDL_DestroySurface(bitmap);
        return NULL;
    }
    if (!rotation) return bitmap;
    SDL_Surface *turned = SDL_CreateSurface(rotation % 2 ? h : w, rotation % 2 ? w : h,
                                            SDL_PIXELFORMAT_BGRA32);
    if (turned) {
        for (int y = 0; y < h; ++y) {
            Uint32 *src = (Uint32 *)((Uint8 *)bitmap->pixels + y * bitmap->pitch);
            for (int x = 0; x < w; ++x) {
                int tx = rotation == 1 ? h-1-y : rotation == 2 ? w-1-x : y;
                int ty = rotation == 1 ? x : rotation == 2 ? h-1-y : w-1-x;
                ((Uint32 *)((Uint8 *)turned->pixels + ty * turned->pitch))[tx] = src[x];
            }
        }
    }
    SDL_DestroySurface(bitmap);
    return turned;
}

enum { AUDIO_RATE = 48000, FRAME_BYTES = 2 * sizeof(float) };

// A rate conversion keeps the last few samples for the next input frame.
// Send them to SDL before resetting the converter or ending playback.
static bool drain_audio(Player *p) {
    float buffer[1024][2];
    uint8_t *data = (uint8_t *)buffer;
    int count;
    while ((count = swr_convert(p->resampler, &data, SDL_arraysize(buffer), NULL, 0)) > 0) {
        if (!SDL_PutAudioStreamData(p->output, data, count * FRAME_BYTES)) return false;
    }
    return count == 0;
}

static bool audio_frame(Player *p) {
    AVFrame *frame = p->frame;
    if (!p->output) {
        SDL_AudioSpec spec = {SDL_AUDIO_F32, 2, AUDIO_RATE};
        p->output = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (!p->output || !SDL_ResumeAudioStreamDevice(p->output)) return false;
    }
    if (frame->sample_rate < 1000 || frame->sample_rate > 768000 ||
        frame->nb_samples > frame->sample_rate * 4) return false;
    if (!p->resampler) {
        p->resampler = swr_alloc();
        p->samples = av_frame_alloc();
        if (!p->resampler || !p->samples) return false;
    }
    AVFrame *out = p->samples;
    av_frame_unref(out);
    out->sample_rate = AUDIO_RATE;
    out->ch_layout = (AVChannelLayout)AV_CHANNEL_LAYOUT_STEREO;
    out->format = AV_SAMPLE_FMT_FLT;
    // WAV often supplies only a channel count. Match swresample's default
    // layout so each packet doesn't look like a change and reset the filter.
    if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
        av_channel_layout_default(&frame->ch_layout, frame->ch_layout.nb_channels);
    // A new audio layout can arrive halfway through a variable stream.
    // The frame API checks the channel count before reading audio planes.
    int rc = swr_convert_frame(p->resampler, out, frame);
    if (rc == AVERROR_INPUT_CHANGED && drain_audio(p) &&
        swr_config_frame(p->resampler, out, frame) >= 0)
        rc = swr_convert_frame(p->resampler, out, frame);
    return rc == 0 && SDL_PutAudioStreamData(p->output, out->data[0],
                                            out->nb_samples * FRAME_BYTES);
}

static PreviewContent state(Player *p) {
    PreviewContent result = {.kind = p->image ? IMAGE : p->video ? VIDEO : AUDIO,
        .duration = p->duration, .position = p->position, .playing = p->request->play};
    if (result.kind == AUDIO && p->audio) {
        SDL_snprintf(result.audio_info, sizeof(result.audio_info), "%s  ·  %d Hz  ·  %d ch",
            avcodec_get_name(p->audio->codec_id), p->audio->sample_rate, p->audio->ch_layout.nb_channels);
    }
    return result;
}

// A bounded presentation queue absorbs packet interleaving. Publish the newest
// due frame only. Never wait for painting or accumulate a backlog on the UI.
static bool pump(Player *p, bool draining) {
    Uint64 deadline = SDL_GetTicks() + 5000;
    for (;;) {
        if (cancelled(p) || SDL_GetTicks() >= deadline) return false;
        double elapsed = (double)(SDL_GetTicksNS() - p->clock) / 1e9;
        p->position = p->request->position + elapsed;
        PreviewContent next = state(p);
        while (p->queued && p->queue[0].timestamp <= p->position + .004) {
            SDL_DestroySurface(next.bitmap);
            next.bitmap = p->queue[0].surface;
            --p->queued;
            SDL_memmove(p->queue, p->queue + 1, p->queued * sizeof(p->queue[0]));
        }
        if (next.bitmap || (!p->video && p->position - p->last_notice >= .08)) {
            if (!preview_publish(p->request, next)) return false;
            p->last_notice = p->position;
        }
        int audio = p->output ? SDL_GetAudioStreamQueued(p->output) : 0;
        if (draining ? !p->queued && audio <= 0 :
            p->queued < SDL_arraysize(p->queue) && audio < AUDIO_RATE * FRAME_BYTES / 6) return true;
        SDL_Delay(3);
    }
}

static bool receive(Player *p, AVCodecContext *decoder, AVPacket *packet, PreviewContent *result) {
    if (!decoder || avcodec_send_packet(decoder, packet) < 0) return true;
    while (!cancelled(p) && avcodec_receive_frame(decoder, p->frame) == 0) {
        bool video = decoder == p->video;
        int index = video ? p->video_index : p->audio_index;
        AVStream *stream = p->format->streams[index];
        double units = av_q2d(stream->time_base);
        int64_t pts = p->frame->best_effort_timestamp;
        double t = pts == AV_NOPTS_VALUE ? p->position : pts * units - p->start;
        // Present the frame covering the seek time, even at low frame rates.
        // Hold the last picture if the audio track runs longer.
        if (video && t < p->request->position) {
#if LIBAVUTIL_VERSION_MAJOR >= 58
            int64_t duration = p->frame->duration;
#else
            int64_t duration = p->frame->pkt_duration;
#endif
            if (duration > 0) {
                double start = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
                bool last = stream->duration > 0 && pts - start + duration >= stream->duration;
                if (!last && t + duration * units <= p->request->position) continue;
                t = p->request->position;
            }
        }
        if (t < p->request->position - .05) continue;
        if (!p->request->play) {
            if (!video) continue;
            *result = state(p);
            result->bitmap = picture(p, &result->width, &result->height);
            return false;
        }
        if (!p->started) {
            p->clock = SDL_GetTicksNS();
            p->started = true;
            p->last_notice = -1;
        }
        if (video && t >= p->position - .14) {
            int w, h;
            SDL_Surface *bitmap = picture(p, &w, &h);
            if (!bitmap) return false;
            p->queue[p->queued].timestamp = SDL_min(t, p->position + .5);
            p->queue[p->queued++].surface = bitmap;
        } else if (!video && !audio_frame(p)) {
            if (!p->video) {
                *result = (PreviewContent){.kind = FAILED, .text = SDL_strdup("Audio output unavailable")};
                return false;
            }
            avcodec_free_context(&p->audio);
            p->audio_index = -1;
            return true;
        }
        if (!pump(p, false)) return false;
    }
    return !cancelled(p);
}

PreviewContent preview_media(const PreviewRequest *request, bool image) {
    Player p = {.request = request, .image = image, .position = request->position,
                .read_budget = request->play ? UINT64_MAX : (128u << 20)};
    PreviewContent result = {0};
    if (!open_player(&p)) goto done;
    if (!p.video && !request->play) { result = state(&p); goto done; }
    while (!cancelled(&p) && av_read_frame(p.format, p.packet) >= 0) {
        int index = p.packet->stream_index;
        if (index == p.video_index && !receive(&p, p.video, p.packet, &result)) goto done;
        if (request->play && index == p.audio_index && !receive(&p, p.audio, p.packet, &result)) goto done;
        av_packet_unref(p.packet);
    }
    if (p.video && !receive(&p, p.video, NULL, &result)) goto done;
    if (request->play && p.audio && !receive(&p, p.audio, NULL, &result)) goto done;
    if (p.audio && p.resampler && !drain_audio(&p)) goto done;
    if (p.output) SDL_FlushAudioStream(p.output);
    if (p.started && pump(&p, true)) {
        result = state(&p);
        result.playing = false;
        result.position = 0;
    }
done:
    close_player(&p);
    if ((!result.kind || (p.image && !result.bitmap)) && !cancelled(&p))
        result = (PreviewContent){.kind = FAILED, .text = SDL_strdup("Unsupported or damaged media")};
    return result;
}
