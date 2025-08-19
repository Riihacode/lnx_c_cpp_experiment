extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
#include <libavutil/imgutils.h>
#include <libavutil/timestamp.h>
#include <libswscale/swscale.h>
}

#include <iostream>

int compress_video(const char* input_path, const char* output_path) {
    AVFormatContext *in_fmt_ctx = nullptr, *out_fmt_ctx = nullptr;
    AVCodecContext *dec_ctx = nullptr, *enc_ctx = nullptr;
    AVStream *in_video_stream = nullptr, *out_video_stream = nullptr;
    AVStream *in_audio_stream = nullptr, *out_audio_stream = nullptr;
    SwsContext *sws_ctx = nullptr;

    AVFrame *in_frame = nullptr, *out_frame = nullptr;
    AVPacket *in_pkt = nullptr, out_pkt;
    int ret;

    int video_stream_idx = -1, audio_stream_idx = -1;

    if ((ret = avformat_open_input(&in_fmt_ctx, input_path, nullptr, nullptr)) < 0) return ret;
    if ((ret = avformat_find_stream_info(in_fmt_ctx, nullptr)) < 0) return ret;

    for (unsigned i = 0; i < in_fmt_ctx->nb_streams; ++i) {
        if (in_fmt_ctx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && video_stream_idx == -1) {
            video_stream_idx = i;
            in_video_stream = in_fmt_ctx->streams[i];
        } else if (in_fmt_ctx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && audio_stream_idx == -1) {
            audio_stream_idx = i;
            in_audio_stream = in_fmt_ctx->streams[i];
        }
    }

    if (!in_video_stream) return -1;

    const AVCodec *decoder = avcodec_find_decoder(in_video_stream->codecpar->codec_id);
    dec_ctx = avcodec_alloc_context3(decoder);
    avcodec_parameters_to_context(dec_ctx, in_video_stream->codecpar);
    avcodec_open2(dec_ctx, decoder, nullptr);

    avformat_alloc_output_context2(&out_fmt_ctx, nullptr, nullptr, output_path);
    if (!out_fmt_ctx) return -1;

    const AVCodec *encoder = avcodec_find_encoder(AV_CODEC_ID_H264);
    enc_ctx = avcodec_alloc_context3(encoder);
    enc_ctx->height = dec_ctx->height;
    enc_ctx->width = dec_ctx->width;
    enc_ctx->pix_fmt = AV_PIX_FMT_YUV420P;
    enc_ctx->time_base = AVRational{1, 30};
    // av_opt_set(enc_ctx->priv_data, "preset", "ultrafast", 0);
    // av_opt_set(enc_ctx->priv_data, "crf", "28", 0);  // Lebih kecil, kualitas lebih rendah, size kecil
    // av_opt_set(enc_ctx->priv_data, "crf", "30", 0);
    // av_opt_set(enc_ctx->priv_data, "preset", "veryfast", 0);
    av_opt_set(enc_ctx->priv_data, "preset", "medium", 0); // bisa juga "slow"
    av_opt_set(enc_ctx->priv_data, "crf", "30", 0);         // ubah ke 24 jika terlalu pecah
    // Jangan set bit_rate, biarkan libx264 yang hitung otomatis berdasarkan crf
    avcodec_open2(enc_ctx, encoder, nullptr);

    out_video_stream = avformat_new_stream(out_fmt_ctx, nullptr);
    avcodec_parameters_from_context(out_video_stream->codecpar, enc_ctx);
    out_video_stream->time_base = enc_ctx->time_base;

    // === Copy audio stream jika ada ===
    if (in_audio_stream) {
        out_audio_stream = avformat_new_stream(out_fmt_ctx, nullptr);
        avcodec_parameters_copy(out_audio_stream->codecpar, in_audio_stream->codecpar);
        out_audio_stream->time_base = in_audio_stream->time_base;
    }

    if (!(out_fmt_ctx->oformat->flags & AVFMT_NOFILE))
        avio_open(&out_fmt_ctx->pb, output_path, AVIO_FLAG_WRITE);
    avformat_write_header(out_fmt_ctx, nullptr);

    sws_ctx = sws_getContext(
        dec_ctx->width, dec_ctx->height, dec_ctx->pix_fmt,
        enc_ctx->width, enc_ctx->height, enc_ctx->pix_fmt,
        SWS_BILINEAR, nullptr, nullptr, nullptr);

    in_frame = av_frame_alloc();
    out_frame = av_frame_alloc();
    in_pkt = av_packet_alloc();
    av_init_packet(&out_pkt);

    out_frame->format = enc_ctx->pix_fmt;
    out_frame->width = enc_ctx->width;
    out_frame->height = enc_ctx->height;
    av_frame_get_buffer(out_frame, 0);

    int64_t pts = 0;

    while (av_read_frame(in_fmt_ctx, in_pkt) >= 0) {
        if (in_pkt->stream_index == video_stream_idx) {
            avcodec_send_packet(dec_ctx, in_pkt);
            while (avcodec_receive_frame(dec_ctx, in_frame) == 0) {
                sws_scale(sws_ctx, in_frame->data, in_frame->linesize, 0, dec_ctx->height,
                          out_frame->data, out_frame->linesize);

                out_frame->pts = pts++;

                avcodec_send_frame(enc_ctx, out_frame);
                while (avcodec_receive_packet(enc_ctx, &out_pkt) == 0) {
                    out_pkt.stream_index = out_video_stream->index;
                    av_packet_rescale_ts(&out_pkt, enc_ctx->time_base, out_video_stream->time_base);
                    av_interleaved_write_frame(out_fmt_ctx, &out_pkt);
                    av_packet_unref(&out_pkt);
                }
            }
        } else if (audio_stream_idx != -1 && in_pkt->stream_index == audio_stream_idx) {
            // Copy langsung audio ke output
            in_pkt->stream_index = out_audio_stream->index;
            av_interleaved_write_frame(out_fmt_ctx, in_pkt);
        }

        av_packet_unref(in_pkt);
    }

    // === Flush encoder ===
    avcodec_send_frame(enc_ctx, nullptr);
    while (avcodec_receive_packet(enc_ctx, &out_pkt) == 0) {
        out_pkt.stream_index = out_video_stream->index;
        av_packet_rescale_ts(&out_pkt, enc_ctx->time_base, out_video_stream->time_base);
        av_interleaved_write_frame(out_fmt_ctx, &out_pkt);
        av_packet_unref(&out_pkt);
    }

    av_write_trailer(out_fmt_ctx);

    sws_freeContext(sws_ctx);
    av_frame_free(&in_frame);
    av_frame_free(&out_frame);
    av_packet_free(&in_pkt);
    avcodec_free_context(&dec_ctx);
    avcodec_free_context(&enc_ctx);
    avformat_close_input(&in_fmt_ctx);
    if (!(out_fmt_ctx->oformat->flags & AVFMT_NOFILE))
        avio_closep(&out_fmt_ctx->pb);
    avformat_free_context(out_fmt_ctx);

    return 0;
}

int main() {
    const char* input = "/home/riiha_dev/drive_storage/video_film/silent_witch.mp4";
    const char* output = "/home/riiha_dev/drive_storage/video_film/output_final.mp4";
    int result = compress_video(input, output);
    if (result < 0) {
        std::cerr << "Compression failed with error code: " << result << "\n";
        return 1;
    }
    std::cout << "Compression succeeded.\n";
    return 0;
}
