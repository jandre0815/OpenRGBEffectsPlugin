/*---------------------------------------------------------*\
| PipeWireCapturer.cpp                                      |
|                                                           |
|   OpenRGB Effects Plugin PipeWire Capturer                |
|                                                           |
|   This file is part of the OpenRGB Effects Plugin project |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include "PipeWireCapturer.h"
#include "OpenRGBEffectsPlugin.h"
#include <unistd.h>
#include <cstring>
#include "SpaPodUtils.h"

// doc https://webrtc.googlesource.com/src/+/refs/heads/main/modules/desktop_capture/linux/wayland/

PipeWireCapturer::PipeWireCapturer(QObject* parent) : QObject(parent)
{
    pw_init(NULL,NULL);
    LOG_VERBOSE("[PipeWireCapturer] Compiled with libpipewire %s, linked with libpipewire %s", pw_get_headers_version(), pw_get_library_version());
}

PipeWireCapturer::~PipeWireCapturer()
{
    StopStream();
}

void PipeWireCapturer::SetDownsampleSize(unsigned int width, unsigned int height)
{
    this->downsample_width = width;
    this->downsample_height = height;
}

void PipeWireCapturer::OnCoreError(void* /*data*/, uint32_t /*id*/, int /*seq*/, int /*res*/, const char* message)
{
    LOG_ERROR("[PipeWireCapturer] OnCoreError: %s", message);
}

void PipeWireCapturer::OnStreamStateChanged(void* /*data*/, pw_stream_state old_state, pw_stream_state state, const char* /*error_message*/)
{
    LOG_VERBOSE("[PipeWireCapturer] Stream state changed from %d to %d", old_state, state);
}

void PipeWireCapturer::OnStreamParamChanged(void* data, uint32_t id, const struct spa_pod* format) {
    PipeWireCapturer* _this = static_cast<PipeWireCapturer*>(data);

    if(!format || id != SPA_PARAM_Format)
    {
        return;
    }

    spa_format_video_raw_parse(format, &_this->video_format);

    LOG_VERBOSE("[PipeWireCapturer] Stream format changed: %ux%u (format: %u)", _this->video_format.size.width, _this->video_format.size.height, _this->video_format.format);
}

// static
void PipeWireCapturer::OnStreamProcess(void* data)
{
    PipeWireCapturer* _this = static_cast<PipeWireCapturer*>(data);

    struct pw_buffer* next_buffer;
    struct pw_buffer* buffer = nullptr;
    next_buffer = pw_stream_dequeue_buffer(_this->stream);

    while(next_buffer)
    {
        buffer = next_buffer;
        next_buffer = pw_stream_dequeue_buffer(_this->stream);

        if (next_buffer)
        {
            pw_stream_queue_buffer(_this->stream, buffer);
        }
    }

    if(!buffer)
    {
        return;
    }

    _this->HandleBuffer(buffer);

    pw_stream_queue_buffer(_this->stream, buffer);
}

void PipeWireCapturer::HandleBuffer(pw_buffer* buffer)
{
    spa_buffer* spa_buffer = buffer->buffer;
    ScopedBuf map;
    std::unique_ptr<uint8_t[]> src_unique_ptr;
    uint8_t* src = nullptr;

    if(spa_buffer->datas[0].chunk->size == 0)
    {
        LOG_ERROR("[PipeWireCapturer] Failed to get video stream: Zero size.");
        return;
    }

    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    int target_fps = (framerate > 0 && framerate <= 60) ? framerate : 30;
    long long elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_frame_time).count();
    if(last_frame_time.time_since_epoch().count() > 0 && elapsed_ms < (1000 / target_fps))
    {
        return;
    }
    last_frame_time = now;

    if(spa_buffer->datas[0].data != nullptr)
    {
        src = static_cast<uint8_t*>(spa_buffer->datas[0].data) + spa_buffer->datas[0].mapoffset;
    }
    else if(spa_buffer->datas[0].type == SPA_DATA_MemFd)
    {
        map.initialize(static_cast<uint8_t*>(
                           mmap(nullptr,
                                spa_buffer->datas[0].maxsize + spa_buffer->datas[0].mapoffset,
                                PROT_READ, MAP_PRIVATE, spa_buffer->datas[0].fd, 0)),
                       spa_buffer->datas[0].maxsize + spa_buffer->datas[0].mapoffset,
                       spa_buffer->datas[0].fd);

        if(!map)
        {
            LOG_ERROR("[PipeWireCapturer] Failed to mmap the memory: %s", std::strerror(errno));
            return;
        }

        src = SPA_MEMBER(map.get(), spa_buffer->datas[0].mapoffset, uint8_t);
    }

    if(!src)
    {
        return;
    }

    unsigned int height = video_format.size.height;
    unsigned int width = video_format.size.width;

    if(width == 0 || height == 0)
    {
        return;
    }

    int stride = spa_buffer->datas[0].chunk->stride;
    if(stride <= 0)
    {
        stride = width * 4;
    }

    QImage img(src, width, height, stride, QImage::Format_RGBA8888);

    QImage processed;
    unsigned int ds_w = (downsample_width > 0) ? downsample_width : 0;
    unsigned int ds_h = (downsample_height > 0) ? downsample_height : 0;

    if(ds_w == 0 || ds_h == 0)
    {
        QSize defaultTarget = QSize(width, height).scaled(160, 160, Qt::KeepAspectRatio);
        ds_w = defaultTarget.width();
        ds_h = defaultTarget.height();
    }

    if(width > ds_w || height > ds_h)
    {
        QSize targetSize = QSize(width, height).scaled(ds_w, ds_h, Qt::KeepAspectRatio);
        processed = img.scaled(targetSize, Qt::IgnoreAspectRatio, Qt::FastTransformation);
    }
    else
    {
        processed = img.copy();
    }

    switch(video_format.format){

    case SPA_VIDEO_FORMAT_BGRA :
    case SPA_VIDEO_FORMAT_BGRx :
        emit NewImage(std::move(processed).rgbSwapped());
        break;

    case SPA_VIDEO_FORMAT_RGBA :
    case SPA_VIDEO_FORMAT_RGBx :
    default:
        emit NewImage(std::move(processed));
        break;
    }
}

pw_stream* PipeWireCapturer::CreateReceivingStream()
{
    pw_properties* reuseProps = pw_properties_new_string("pipewire.client.reuse=1");
    pw_stream* stream = pw_stream_new(core, "webrtc-consume-stream", reuseProps);
    uint8_t buffer[2048] = {};

    spa_pod_builder builder = spa_pod_builder{buffer, sizeof(buffer), 0, 0, 0, 0, 0, 0};
    std::vector<const spa_pod*> params;

    struct spa_rectangle resolution = SPA_RECTANGLE(width, height);

    params.push_back(SpaPodUtils::CreateFormatOptions(&builder, &resolution, framerate));
    pw_stream_add_listener(stream, &stream_listener, &stream_events, this);

    if(pw_stream_connect(stream, PW_DIRECTION_INPUT, node_id,
                          (pw_stream_flags)(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), params.data(), params.size()) != 0)
    {
        LOG_ERROR("[PipeWireCapturer] Could not connect receiving stream.");
        return nullptr;
    }

    return stream;
}

void PipeWireCapturer::StartStream(quint32 id, int fd, unsigned int width, unsigned int height, unsigned int framerate)
{
    LOG_VERBOSE("[PipeWireCapturer] StartStream (node_id=%u, fd=%d, %ux%u @ %u fps)", id, fd, width, height, framerate);

    this->width = width;
    this->height = height;
    this->framerate = framerate;

    node_id = id;
    this->fd = fd;

    main_loop = pw_thread_loop_new("pipewire-main-loop", nullptr);
    pw_thread_loop_lock(main_loop);

    context = pw_context_new(pw_thread_loop_get_loop(main_loop), nullptr, 0);

    if(!context)
    {
        LOG_ERROR("[PipeWireCapturer] Failed to create PipeWire context");
        return;
    }

    core = pw_context_connect_fd(context, fd, nullptr, 0);

    if(!core)
    {
        LOG_ERROR("[PipeWireCapturer] Failed to connect PipeWire context");
        return;
    }

    core_events.version = PW_VERSION_CORE_EVENTS;
    core_events.error = &OnCoreError;
    stream_events.version = PW_VERSION_STREAM_EVENTS;
    stream_events.state_changed = &OnStreamStateChanged;
    stream_events.param_changed = &OnStreamParamChanged;
    stream_events.process = &OnStreamProcess;

    pw_core_add_listener(core, &core_listener, &core_events, this);

    stream = CreateReceivingStream();

    if(!stream)
    {
        LOG_ERROR("[PipeWireCapturer] Failed to create PipeWire stream");
        return;
    }

    if(pw_thread_loop_start(main_loop) < 0)
    {
        LOG_ERROR("[PipeWireCapturer] Failed to start main PipeWire loop");
        return;
    }

    pw_thread_loop_unlock(main_loop);

    LOG_VERBOSE("[PipeWireCapturer] Main loop unlocked");
}

void PipeWireCapturer::StopStream()
{
    LOG_VERBOSE("[PipeWireCapturer] Stopping PipeWire stream");

    if(main_loop)
    {
        pw_thread_loop_wait(main_loop);
        pw_thread_loop_stop(main_loop);        
    }

    if(stream)
    {
        pw_stream_disconnect(stream);
        pw_stream_destroy(stream);
        stream = nullptr;
    }

    if(core)
    {
        pw_core_disconnect(core);
        core = nullptr;
    }

    if(context)
    {
        pw_context_destroy(context);
        context = nullptr;
    }

    if(main_loop)
    {
        pw_thread_loop_destroy(main_loop);
        main_loop = nullptr;
    }

    if(fd > 0)
    {
        close(fd);
        fd = -1;
    }
}
