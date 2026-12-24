/*
 * Copyright (c) 2003 Bilibili
 * Copyright (c) 2003 Fabrice Bellard
 * Copyright (c) 2013-2015 Zhang Rui <bbcallen@gmail.com>
 * Copyright (c) 2019 debugly <qianlongxu@gmail.com>
 *
 * This file is part of FSPlayer.
 *
 * FSPlayer is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FSPlayer is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FSPlayer; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#ifndef FFPLAY__FF_FFPLAY_DEF_H
#define FFPLAY__FF_FFPLAY_DEF_H

/**
 * @file
 * simple media player based on the FFmpeg libraries
 */

#include "config.h"
#include "ff_hwdec_recovery.h"
#include <inttypes.h>
#include <math.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>

#include "libavutil/avstring.h"
#include "libavutil/eval.h"
#include "libavutil/mathematics.h"
#include "libavutil/pixdesc.h"
#include "libavutil/imgutils.h"
#include "libavutil/dict.h"
#include "libavutil/fifo.h"
#include "libavutil/parseutils.h"
#include "libavutil/samplefmt.h"
#include "libavutil/time.h"
#include "libavformat/avformat.h"
#if defined(__ANDROID__)
#include "libavcodec/bsf.h"
#endif
#include "libswscale/swscale.h"
#include "libavutil/opt.h"
#include "libswresample/swresample.h"

#if CONFIG_AUDIO_AVFILTER || CONFIG_VIDEO_AVFILTER
# include "libavfilter/avfilter.h"
# include "libavfilter/buffersink.h"
# include "libavfilter/buffersrc.h"
#endif

#include <stdbool.h>
#include "ijkmeta.h"
#include "ff_ffinc.h"
#include "ff_ffmsg_queue.h"
#include "ff_ffpipenode.h"
#include "ff_subtitle_def.h"
#include "ijkavformat/ijkiomanager.h"
#include "ijkavformat/ijkioapplication.h"

#define DEFAULT_HIGH_WATER_MARK_IN_BYTES        (256 * 1024)
#define SALTATION_RETURN_VALUE 1000
/*
 * START: buffering after prepared/seeked
 * NEXT:  buffering for the second time after START
 * MAX:   ...
 */
#define DEFAULT_FIRST_HIGH_WATER_MARK_IN_MS     (100)
#define DEFAULT_NEXT_HIGH_WATER_MARK_IN_MS      (1 * 1000)
#define DEFAULT_LAST_HIGH_WATER_MARK_IN_MS      (5 * 1000)

#define BUFFERING_CHECK_PER_BYTES               (512)
#define BUFFERING_CHECK_PER_MILLISECONDS        (500)
#define FAST_BUFFERING_CHECK_PER_MILLISECONDS   (50)
#define MAX_RETRY_CONVERT_IMAGE                 (3)

#define DEFAULT_QUEUE_SIZE (5 * 1024 * 1024)
#define MAX_QUEUE_SIZE     (50 * 1024 * 1024)
#define MAX_ACCURATE_SEEK_TIMEOUT (5000)
#define DEFAULT_MIN_FRAMES  50000
#define MIN_MIN_FRAMES      2
#define MAX_MIN_FRAMES      50000
#define MIN_FRAMES (ffp->dcc.min_frames)
#define EXTERNAL_CLOCK_MIN_FRAMES 2
#define EXTERNAL_CLOCK_MAX_FRAMES 10
#define MAX_PACKETS_CACHE_DURATION 10

/* Minimum SDL audio buffer size, in samples. */
#define SDL_AUDIO_MIN_BUFFER_SIZE 512
/* Calculate actual buffer size keeping in mind not cause too frequent audio callbacks */
#define SDL_AUDIO_MAX_CALLBACKS_PER_SEC 30

/* Step size for volume control */
#define SDL_VOLUME_STEP (SDL_MIX_MAXVOLUME / 50)

/* no AV sync correction is done if below the minimum AV sync threshold */
#define AV_SYNC_THRESHOLD_MIN 0.04
/* AV sync correction is done if above the maximum AV sync threshold */
#define AV_SYNC_THRESHOLD_MAX 0.1
/* If a frame duration is longer than this, it will not be duplicated to compensate AV sync */
#define AV_SYNC_FRAMEDUP_THRESHOLD 0.15
/* no AV correction is done if too big error */
#define AV_NOSYNC_THRESHOLD 100.0

/* maximum audio speed change to get correct sync */
#define SAMPLE_CORRECTION_PERCENT_MAX 10

/* external clock speed adjustment constants for realtime sources based on buffer fullness */
#define EXTERNAL_CLOCK_SPEED_MIN  0.900
#define EXTERNAL_CLOCK_SPEED_MAX  1.010
#define EXTERNAL_CLOCK_SPEED_STEP 0.001

/* we use about AUDIO_DIFF_AVG_NB A-V differences to make the average */
#define AUDIO_DIFF_AVG_NB   20

/* polls for possible required screen refresh at least this often, should be less than 1/fps */
#define REFRESH_RATE 0.01

/* NOTE: the size must be big enough to compensate the hardware audio buffersize size */
/* TODO: We assume that a decoded and resampled frame fits into this buffer */
#define SAMPLE_ARRAY_SIZE (8 * 65536)

#define MIN_PKT_DURATION 15

#define MAX_DEVIATION 200000   // 200ms
#define FS_EXCHANGE_DECODER_FLAG -1000

typedef struct MyAVPacketList {
    AVPacket *pkt;
    int serial;
} MyAVPacketList;

typedef struct PacketQueue {
    AVFifo *pkt_list;
    int nb_packets;
    int size;
    int64_t duration;
    int abort_request;
    int serial;
    SDL_mutex *mutex;
    SDL_cond *cond;
    MyAVPacketList *recycle_pkt;
    int recycle_count;
    int is_buffer_indicator;
} PacketQueue;

// #define VIDEO_PICTURE_QUEUE_SIZE 3
#define VIDEO_PICTURE_QUEUE_SIZE_MIN        (3)
#define VIDEO_PICTURE_QUEUE_SIZE_MAX        (16)
#define VIDEO_PICTURE_QUEUE_SIZE_DEFAULT    (VIDEO_PICTURE_QUEUE_SIZE_MIN)
#define SUBPICTURE_QUEUE_SIZE 16
#define SAMPLE_QUEUE_SIZE 9
#define FRAME_QUEUE_SIZE FFMAX(SAMPLE_QUEUE_SIZE, FFMAX(VIDEO_PICTURE_QUEUE_SIZE_MAX, SUBPICTURE_QUEUE_SIZE))

#define VIDEO_MAX_FPS_DEFAULT 30

typedef struct AudioParams {
    int freq;
    AVChannelLayout ch_layout;
    enum AVSampleFormat fmt;
    int frame_size;
    int bytes_per_sec;
} AudioParams;

typedef struct Clock {
    double pts;           /* clock base */
    double pts_drift;     /* clock base minus time at which we updated the clock */
    double last_updated;
    double speed;
    int clock_serial;           /* clock is based on a packet with this serial */
    int paused;
    int *queue_serial;    /* pointer to the current packet queue serial, used for obsolete clock detection */
    float extra_delay;   /* user can set the delay*/
    char name[10];
} Clock;

typedef struct FrameData {
    int64_t pkt_pos;
} FrameData;

/* Common struct for handling all types of decoded data and allocated render buffers. */
typedef struct Frame {
    AVFrame *frame;
    AVSubtitle sub;
    FFSubtitleBuffer *sub_list[SUB_REF_MAX_LEN];
    int frame_serial;
    double pts;           /* presentation timestamp for the frame */
    double duration;      /* estimated duration of the frame */
    int64_t pos;          /* byte position of the frame in the input file */
    SDL_VoutOverlay *bmp;
    int allocated;
    int width;
    int height;
    /* Display dimensions carried to the renderer (was SDL_VoutOverlay->w/h).
       Single-frame: equals width/height. HEIC tile-grid: the grid's display size
       (tmeta->w/h), which differs from width/height (the padded canvas size). */
    int disp_w;
    int disp_h;
    int format;
    AVRational sar;
    int shown;
    float fps;
    int auto_z_rotate_degrees;
} Frame;

typedef struct FrameQueue {
    Frame queue[FRAME_QUEUE_SIZE];
    int rindex;
    int windex;
    int size;
    int max_size;
    int keep_last;
    int rindex_shown;
    SDL_mutex *mutex;
    SDL_cond *cond;
    PacketQueue *pktq;
    double duration;//s
} FrameQueue;

enum {
    AV_SYNC_AUDIO_MASTER, /* default choice */
    AV_SYNC_VIDEO_MASTER,
    AV_SYNC_EXTERNAL_CLOCK, /* synchronize to an external clock */
};

typedef struct Decoder {
    AVPacket *pkt;
    PacketQueue *queue;
    AVCodecContext *avctx;
    int pkt_serial;
    int finished;
    int packet_pending;
    int bfsc_ret;
    uint8_t *bfsc_data;

#if defined(__ANDROID__)
    /* 见 decoder_bsf_init：补齐解码器要求的码流封装（MP4 的 AVCC -> Annex-B） */
    AVBSFContext *bsf;
    int bsf_insert_aud;
#endif


    SDL_cond *empty_queue_cond;
    int64_t start_pts;
    AVRational start_pts_tb;
    int64_t next_pts;
    AVRational next_pts_tb;
    SDL_Thread *decoder_tid;
    SDL_Thread _decoder_tid;

    SDL_Profiler decode_profiler;
    Uint64 first_frame_decoded_time;
    int    first_frame_decoded;
    int    after_seek_frame;
    Uint64 start_seek_time;
    
    int hw_failed_count;
    
#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
    /**
     * ijkplayer 式关键帧封包缓存（issue #68）。
     *
     * 硬解（VideoToolbox）会话被系统回收（例如 App 进入后台再回到前台）后，
     * 解码器必须从关键帧重新开始解码；而封包队列里的下一帧往往是 P/B 帧，
     * 会被解码器丢弃，直到 demuxer 送来下一个关键帧为止，画面因此卡顿数秒。
     *
     * 这里缓存最近一个关键帧之后的全部视频封包，硬解失败时直接从缓存里的
     * 关键帧重放，立即恢复出图（对应 ijkplayer IJKVideoToolBoxAsync.m 中
     * m_buffer_packet / recovery_drop_packet 的做法）。
     */
    AVPacket *kpkt_cache;           /* 从关键帧开始的封包缓存 */
    int       kpkt_cache_count;
    int       kpkt_cache_capacity;
    int       kpkt_cache_bytes;
    int       kpkt_cache_has_keyframe;
    int       kpkt_replay_index;    /* < kpkt_replay_total 时处于重放态 */
    int       kpkt_replay_total;
    int64_t   last_output_pts;     /* Last video frame delivered; never present replayed frames again. */
    int64_t   replay_discard_through_pts;
    int       kpkt_restart_count;   /* 连续重启次数，成功出图后清零 */
#endif
} Decoder;

typedef struct FFSubtitle FFSubtitle;

typedef struct VideoState {
    SDL_Thread *read_tid;
    SDL_Thread _read_tid;
    const AVInputFormat *iformat;
    int abort_request;
    int force_refresh_sub_changed;//changed sub prefercence or close sub.
    int force_refresh_pic;//changed sub prefercence or close sub.
    int force_refresh;
#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
    int video_restart_from_keyframe_req;//外部请求视频硬解从关键帧缓存重启（issue #68）
#endif
    int paused;
    int last_paused;
    int queue_attachments_req;
    int seek_req;
    int seek_flags;
    int64_t seek_pos;
    int64_t seek_rel;
    
    AVFormatContext *ic;
    int realtime;

    Clock audclk;
    Clock vidclk;
    Clock extclk;

    FrameQueue pictq;
    FrameQueue sampq;

    Decoder auddec;
    Decoder viddec;
    
    int audio_stream;

    int av_sync_type;
    void *handle;
    double audio_clock;
    int audio_clock_serial;
    double audio_diff_cum; /* used for AV difference average computation */
    double audio_diff_avg_coef;
    double audio_diff_threshold;
    int audio_diff_avg_count;
    AVStream *audio_st;
    PacketQueue audioq;
    int audio_hw_buf_size;
    uint8_t *audio_buf;
    uint8_t *audio_buf1;
    short *audio_new_buf;  /* for soundtouch buf */
    unsigned int audio_buf_size; /* in bytes */
    unsigned int audio_buf1_size;
    unsigned int audio_new_buf_size;
    int audio_buf_index; /* in bytes */
    int audio_volume;
    int muted;
    struct AudioParams audio_src;
#if CONFIG_AUDIO_AVFILTER
    struct AudioParams audio_filter_src;
#endif
    struct AudioParams audio_tgt;
    struct SwrContext *swr_ctx;
    int frame_drops_early;
    int frame_drops_late;
    int continuous_frame_drops_early;

    enum ShowMode {
        SHOW_MODE_NONE = -1, SHOW_MODE_VIDEO = 0, SHOW_MODE_WAVES, SHOW_MODE_RDFT, SHOW_MODE_NB
    } show_mode;
    int16_t sample_array[SAMPLE_ARRAY_SIZE];
    int sample_array_index;
    int last_i_start;
    double last_vis_time;
    double frame_timer;
    double frame_last_returned_time;
    double frame_last_filter_delay;
    int video_stream;
    AVStream *video_st;
    PacketQueue videoq;
    double max_frame_duration;      // maximum duration of a frame - above this, we consider the jump a timestamp discontinuity
    int eof;
    char *filename;
    int width, height, xleft, ytop;
    int step;//for step mode
    int step_on_seeking;//for seeking display a frame
#if CONFIG_AUDIO_AVFILTER
    AVFilterContext *in_audio_filter;   // the first filter in the audio chain
    AVFilterContext *out_audio_filter;  // the last filter in the audio chain
    AVFilterGraph *agraph;              // audio filter graph
#endif
#if CONFIG_VIDEO_AVFILTER
    AVFilterContext *in_video_filter;   // the first filter in the video chain
    AVFilterContext *out_video_filter;  // the last filter in the video chain
#endif

    SDL_cond *continue_read_thread;

    /* extra fields */
    SDL_mutex  *play_mutex; // only guard state, do not block any long operation
    SDL_Thread *video_refresh_tid;
    SDL_Thread _video_refresh_tid;

    int buffering_on;
    int pause_req;

    int dropping_frame;
    int is_video_high_fps; // above 30fps
    int is_video_high_res; // above 1080p

    PacketQueue *buffer_indicator_queue;

    volatile int latest_video_seek_load_serial;
    volatile int latest_audio_seek_load_serial;
    volatile int64_t latest_seek_load_start_at;

    int drop_aframe_count;
    int drop_vframe_count;
    
    //record the frame serial
    int drop_aframe_serial;
    int drop_vframe_serial;
    
    int64_t accurate_seek_start_time;
    volatile int64_t accurate_seek_vframe_pts;
    volatile int64_t accurate_seek_aframe_pts;
    volatile double audio_accurate_seek_drop_diff;
    int audio_accurate_seek_req;
    int video_accurate_seek_req;
    SDL_mutex *accurate_seek_mutex;
    SDL_cond  *video_accurate_seek_cond;
    SDL_cond  *audio_accurate_seek_cond;
    volatile int initialized_decoder;
    int seek_buffering;
    FFSubtitle *ffSub;
} VideoState;

/*****************************************************************************
 * end at line 330 in ffplay.c
 * near packet_queue_put
 ****************************************************************************/
typedef struct FFTrackCacheStatistic
{
    int64_t duration;//ms
    int64_t bytes;
    int64_t packets;
} FFTrackCacheStatistic;

typedef struct FFStatistic
{
    float vfps;
    float vfps_probe;
    float vdps;
    float avdelay;
    float vmdiff;
    int64_t bit_rate;
    int sar_num;
    int sar_den;

    FFTrackCacheStatistic video_cache;
    FFTrackCacheStatistic audio_cache;

    int64_t buf_backwards;
    int64_t buf_forwards;
    int64_t buf_capacity;
    SDL_SpeedSampler2 tcp_read_sampler;
    int64_t latest_seek_load_duration;
    int64_t byte_count;
    int64_t cache_physical_pos;
    int64_t cache_file_forwards;
    int64_t cache_file_pos;
    int64_t cache_count_bytes;
    int64_t logical_file_size;
    int drop_frame_count;
    int decode_frame_count;
    float drop_frame_rate;
} FFStatistic;

#define FFP_TCP_READ_SAMPLE_RANGE 2000
inline static void ffp_reset_statistic(FFStatistic *dcc)
{
    memset(dcc, 0, sizeof(FFStatistic));
    SDL_SpeedSampler2Reset(&dcc->tcp_read_sampler, FFP_TCP_READ_SAMPLE_RANGE);
}

typedef struct FFDemuxCacheControl
{
    int min_frames;
    int max_buffer_size;
    int high_water_mark_in_bytes;

    int first_high_water_mark_in_ms;
    int next_high_water_mark_in_ms;
    int last_high_water_mark_in_ms;
    int current_high_water_mark_in_ms;
} FFDemuxCacheControl;

inline static void ffp_reset_demux_cache_control(FFDemuxCacheControl *dcc)
{
    dcc->min_frames                = DEFAULT_MIN_FRAMES;
    dcc->max_buffer_size           = 0;//when user not set,use auto decision
    dcc->high_water_mark_in_bytes  = DEFAULT_HIGH_WATER_MARK_IN_BYTES;

    dcc->first_high_water_mark_in_ms    = DEFAULT_FIRST_HIGH_WATER_MARK_IN_MS;
    dcc->next_high_water_mark_in_ms     = DEFAULT_NEXT_HIGH_WATER_MARK_IN_MS;
    dcc->last_high_water_mark_in_ms     = DEFAULT_LAST_HIGH_WATER_MARK_IN_MS;
    dcc->current_high_water_mark_in_ms  = DEFAULT_FIRST_HIGH_WATER_MARK_IN_MS;
}

/* ffplayer */
struct IjkMediaMeta;
struct FS_Pipeline;
typedef struct FFPlayer {
    const AVClass *av_class;

    /* ffplay context */
    VideoState *is;

    /* format/codec options */
    AVDictionary *format_opts;
    AVDictionary *codec_opts;
    AVDictionary *sws_dict;
    AVDictionary *player_opts;
    AVDictionary *swr_opts;
    AVDictionary *swr_preset_opts;

    /* ffplay options specified by the user */
    char *input_filename;
    int audio_disable;
    int video_disable;
    int subtitle_disable;
    int seek_by_bytes;
    int display_disable;
    int show_status;
    int external_clock_no_audio;
    int64_t start_time;
    int64_t duration;
    int fast;
    int genpts;
    int lowres;
    int decoder_reorder_pts;
    int autoexit;
    int loop;
    int framedrop;
    int64_t seek_at_start;
    int subtitle_mix;
    int infinite_buffer;
    enum ShowMode show_mode;
    char *audio_codec_name;
    char *video_codec_name;
    double rdftspeed;

    int autorotate;
    int find_stream_info;
    unsigned sws_flags;

    int64_t audio_callback_time;

    /* extra fields */
    SDL_Aout *aout;
    SDL_Vout *vout;
    struct SDL_GPU  *gpu;
    struct FS_Pipeline *pipeline;
    struct FS_Pipenode *node_vdec;

    int sar_num;
    int sar_den;

    Uint32 overlay_format;

    int prepared;
    int auto_resume;
    int error;
    int error_count;
    int start_on_prepared;
    int first_video_frame_rendered;
    int first_audio_frame_rendered;
    int sync_av_start;

    MessageQueue msg_queue;

    int64_t playable_duration_ms;

    int packet_buffering;
    int pictq_size;
    int max_fps;
    int startup_volume;

    int videotoolbox_hwaccel;
    int cvpixelbufferpool;
    int copy_hw_frame;
    int deinterlace;
    
    int mediacodec_all_videos;
    int mediacodec_avc;
    int mediacodec_hevc;
    int mediacodec_mpeg2;
    int mediacodec_mpeg4;
    int mediacodec_handle_resolution_change;
    int mediacodec_auto_rotate;

    int opensles;
    int soundtouch_enable;

    char *iformat_name;

    int no_time_adjust;
    double preset_5_1_center_mix_level;

    struct IjkMediaMeta *meta;

    SDL_SpeedSampler vfps_sampler;
    SDL_SpeedSampler vdps_sampler;

    /* filters */
#if CONFIG_VIDEO_AVFILTER
    const char *vfilters;
    char *vfilter0;
    SDL_mutex  *vf_mutex;
    int         vf_changed;
#endif
#if CONFIG_AUDIO_AVFILTER
    char *afilters;
    SDL_mutex  *af_mutex;
    int         af_changed;
#endif
    
    float       pf_playback_rate;
    int         pf_playback_rate_changed;
    float       pf_playback_volume;
    int         pf_playback_volume_changed;

    void               *inject_opaque;
    void               *ijkio_inject_opaque;
    FFStatistic         stat;
    FFDemuxCacheControl dcc;

    AVApplicationContext *app_ctx;
    IjkIOManagerContext *ijkio_manager_ctx;

    int enable_accurate_seek;
    int accurate_seek_timeout;
    int seek_in_buffer;
    int mediacodec_sync;
    int skip_calc_frame_rate;
    int async_init_decoder;
    char *video_mime_type;
    char *mediacodec_default_name;
    int ijkmeta_delay_init;
    int render_wait_start;

    ijk_audio_samples_callback audio_samples_callback;
    
    FSSubtitlePreference sp;

    int video_scaling_mode;   // 画面缩放模式，见 FFP_PROP_INT64_VIDEO_SCALING_MODE
    int video_renderer;       // Android option: 0 auto, 1 OpenGL ES3, 2 Vulkan

    /* 画面手动三轴旋转（度），见 FFP_PROP_FLOAT_VIDEO_*_ROTATE_DEGREES；
       语义对齐 iOS 的 xRotateDegrees/yRotateDegrees/zRotateDegrees */
    float x_rotate_degrees;
    float y_rotate_degrees;
    float z_rotate_degrees;
    
    //icy update
    int64_t icy_update_period;//ms
    int channel_config;
    
    //record
    int movie_mixing;
    void * movie_muxer;
    
    int movie_recording;
    void * movie_recorder;
} FFPlayer;

#define fftime_to_seconds(ts)      (av_rescale(ts, 1, AV_TIME_BASE))
#define fftime_to_milliseconds(ts) (av_rescale(ts, 1000, AV_TIME_BASE))
#define milliseconds_to_fftime(ms) (av_rescale(ms, AV_TIME_BASE, 1000))
#define seconds_to_fftime(ms)      (av_rescale(ms, AV_TIME_BASE, 1))

inline static void ffp_reset_internal(FFPlayer *ffp)
{
    /* ffp->is closed in stream_close() */
    av_opt_free(ffp);

    /* format/codec options */
    av_dict_free(&ffp->format_opts);
    av_dict_free(&ffp->codec_opts);
    av_dict_free(&ffp->sws_dict);
    av_dict_free(&ffp->player_opts);
    av_dict_free(&ffp->swr_opts);
    av_dict_free(&ffp->swr_preset_opts);

    /* ffplay options specified by the user */
    av_freep(&ffp->input_filename);
    ffp->audio_disable          = 0;
    ffp->video_disable          = 0;
    ffp->seek_by_bytes          = -1;
    ffp->display_disable        = 0;
    ffp->show_status            = -1;
    ffp->external_clock_no_audio = 0;
    ffp->start_time             = AV_NOPTS_VALUE;
    ffp->duration               = AV_NOPTS_VALUE;
    ffp->fast                   = 1;
    ffp->genpts                 = 0;
    ffp->lowres                 = 0;
    ffp->decoder_reorder_pts    = -1;
    ffp->autoexit               = 0;
    ffp->loop                   = 1;
    ffp->framedrop              = 0; // option
    ffp->seek_at_start          = 0;
    ffp->infinite_buffer        = -1;
    ffp->show_mode              = SHOW_MODE_NONE;
    av_freep(&ffp->audio_codec_name);
    av_freep(&ffp->video_codec_name);
    ffp->rdftspeed              = 0.02;
#if CONFIG_VIDEO_AVFILTER
    av_freep(&ffp->vfilters);
    ffp->vfilter0               = NULL;
    SDL_DestroyMutexP(&ffp->vf_mutex);
    ffp->vf_changed             = 0;
#endif
#if CONFIG_AUDIO_AVFILTER
    ffp->afilters               = NULL;
    SDL_DestroyMutexP(&ffp->af_mutex);
    ffp->af_changed             = 0;
#endif
    
    ffp->autorotate             = 1;
    ffp->find_stream_info       = 1;

    ffp->sws_flags              = SWS_FAST_BILINEAR;

    /* current context */
    ffp->audio_callback_time    = 0;

    /* extra fields */
    ffp->aout                   = NULL; /* reset outside */
    ffp->vout                   = NULL; /* reset outside */
    ffp->pipeline               = NULL;
    ffp->node_vdec              = NULL;
    
    ffp->sar_num                = 0;
    ffp->sar_den                = 0;
    ffp->overlay_format         = SDL_FCC__GLES2;
    ffp->prepared               = 0;
    ffp->auto_resume            = 0;
    ffp->error                  = 0;
    ffp->error_count            = 0;
    ffp->start_on_prepared      = 1;
    ffp->first_video_frame_rendered = 0;
    ffp->sync_av_start          = 1;
    ffp->enable_accurate_seek   = 0;
    ffp->accurate_seek_timeout  = MAX_ACCURATE_SEEK_TIMEOUT;
    ffp->seek_in_buffer         = 1;

    ffp->playable_duration_ms           = 0;

    ffp->packet_buffering               = 1;
    ffp->pictq_size                     = VIDEO_PICTURE_QUEUE_SIZE_DEFAULT; // option
    ffp->max_fps                        = 31; // option

    ffp->videotoolbox_hwaccel           = 1; // option
    ffp->cvpixelbufferpool              = 1; // option
    ffp->deinterlace                    = 0; // option

    ffp->mediacodec_all_videos          = 0; // option
    ffp->mediacodec_avc                 = 0; // option
    ffp->mediacodec_hevc                = 0; // option
    ffp->mediacodec_mpeg2               = 0; // option
    ffp->mediacodec_handle_resolution_change = 0; // option
    ffp->mediacodec_auto_rotate         = 0; // option

    ffp->opensles                       = 0; // option
    ffp->soundtouch_enable              = 0; // option

    /*
     * 字幕偏好必须有初值：ffp_apply_subtitle_preference 会把它推给字幕组件，
     * 全 0 的偏好会把 libass 的字体缩放设成 0（字号 0 -> 一张图都渲染不出来）。
     * 这里和 ff_subtitle 内部默认值保持一致。
     */
    ffp->sp = fs_subtitle_default_preference();

    ffp->video_renderer                 = 0; // option: auto, retain initialized vout across reset
    ffp->video_scaling_mode             = 0; // option: 等比完整显示
    ffp->x_rotate_degrees               = 0.0f;
    ffp->y_rotate_degrees               = 0.0f;
    ffp->z_rotate_degrees               = 0.0f;

    ffp->iformat_name                   = NULL; // option

    ffp->no_time_adjust                 = 0; // option
    ffp->async_init_decoder             = 0; // option
    ffp->video_mime_type                = NULL; // option
    ffp->mediacodec_default_name        = NULL; // option
    ffp->ijkmeta_delay_init             = 0; // option
    ffp->render_wait_start              = 0;

    ijkmeta_reset(ffp->meta);

    SDL_SpeedSamplerReset(&ffp->vfps_sampler);
    SDL_SpeedSamplerReset(&ffp->vdps_sampler);

    /* filters */
    ffp->pf_playback_rate               = 1.0f;
    ffp->pf_playback_rate_changed       = 0;
    ffp->pf_playback_volume             = 1.0f;
    ffp->pf_playback_volume_changed     = 0;

    av_application_closep(&ffp->app_ctx);
    ijkio_manager_destroyp(&ffp->ijkio_manager_ctx);

    msg_queue_flush(&ffp->msg_queue);

    ffp->inject_opaque = NULL;
    ffp->ijkio_inject_opaque = NULL;
    ffp_reset_statistic(&ffp->stat);
    ffp_reset_demux_cache_control(&ffp->dcc);
    ffp->channel_config = 0;
}

inline static void ffp_notify_msg1(FFPlayer *ffp, int what) {
    if (!ffp) {
        return;
    }
    msg_queue_put_simple3(&ffp->msg_queue, what, 0, 0);
}

inline static void ffp_notify_msg2(FFPlayer *ffp, int what, int arg1) {
    if (!ffp) {
        return;
    }
    msg_queue_put_simple3(&ffp->msg_queue, what, arg1, 0);
}

inline static void ffp_notify_str2(FFPlayer *ffp, int what, const char *str) {
    if (!ffp) {
        return;
    }
    msg_queue_put_str(&ffp->msg_queue, what, str);
}

inline static void ffp_notify_msg3(FFPlayer *ffp, int what, int arg1, int arg2) {
    if (!ffp) {
        return;
    }
    msg_queue_put_simple3(&ffp->msg_queue, what, arg1, arg2);
}

inline static void ffp_notify_msg4(FFPlayer *ffp, int what, int arg1, int arg2, void *obj, int obj_len) {
    if (!ffp) {
        return;
    }
    msg_queue_put_simple4(&ffp->msg_queue, what, arg1, arg2, obj, obj_len);
}

inline static void ffp_remove_msg(FFPlayer *ffp, int what) {
    if (!ffp) {
        return;
    }
    msg_queue_remove(&ffp->msg_queue, what);
}

#define FFTRACE ALOGW

#define AVCODEC_MODULE_NAME    "avcodec"
#define MEDIACODEC_MODULE_NAME "MediaCodec"

int decoder_init(Decoder *d, AVCodecContext *avctx, PacketQueue *queue, SDL_cond *empty_queue_cond);
int decoder_start(Decoder *d, int (*fn)(void *), void *arg, const char *name);
#if defined(__ANDROID__)
int decoder_bsf_init(Decoder *d, AVCodecContext *avctx, AVStream *st);
int decoder_extradata_annexb(AVCodecContext *avctx, AVStream *st);
#endif
void decoder_destroy(Decoder *d);
void decoder_abort(Decoder *d, FrameQueue *fq);

void show_dict_pretty(void *avcl, const char *tag, AVDictionary *dict);
#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
/* 关键帧封包缓存（issue #68）：硬解会话失效后从最近的关键帧重放 */
void decoder_kpkt_cache_reset(Decoder *d);
void decoder_kpkt_cache_append(Decoder *d, const AVPacket *pkt);
#endif

#endif
