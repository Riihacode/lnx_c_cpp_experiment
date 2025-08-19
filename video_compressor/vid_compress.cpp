// // vcompress.cpp — Minimal-yet-correct FFmpeg-based video compressor in C++
// // - Transcodes video to H.264 (libx264), H.265 (libx265) or AV1 (libaom-av1)
// // - CRF-based quality (smaller file ≈ higher CRF; default 23 for H.264)
// // - Preset controls speed/efficiency (ultrafast … placebo; default medium)
// // - Optional scaling; defaults to keeping source resolution
// // - Audio: encodes to AAC (transparent ~160–192 kbps) to maximize compatibility
// // - Container chosen from output extension (e.g., .mp4, .mkv, .webm)
// //
// // Build (Linux/Arch examples):
// //   sudo pacman -S ffmpeg
// //   g++ -std=c++17 vcompress.cpp -o vcompress \
// //       $(pkg-config --cflags --libs libavformat libavcodec libswscale libswresample libavutil)
// //
// // Usage:
// //   ./vcompress input.mp4 output.mp4 \
// //       --codec h264|hevc|av1 \
// //       --crf 23 \
// //       --preset medium \
// //       --scale 0x0       # keep original (WxH like 1280x720 to scale)
// //       --ab 160k         # audio bitrate (aac)
// //
// // Notes:
// // - Requires FFmpeg ≥ 5 (uses AVChannelLayout API). Tested with 6/7 APIs.
// // - For H.264/H.265 you’ll likely need libx264/libx265 enabled in your FFmpeg build.
// // - This code aims to be compact but correct; error-handling is explicit.

// extern "C" {
// #include <libavformat/avformat.h>
// #include <libavcodec/avcodec.h>
// #include <libavutil/avutil.h>
// #include <libavutil/opt.h>
// #include <libavutil/channel_layout.h>
// #include <libavutil/samplefmt.h>
// #include <libavutil/rational.h>
// #include <libavutil/imgutils.h>
// #include <libswscale/swscale.h>
// #include <libswresample/swresample.h>
// }

// #include <cstdio>
// #include <cstdlib>
// #include <cstring>
// #include <string>
// #include <vector>
// #include <optional>
// #include <iostream>

// struct Options {
//     std::string in, out;
//     std::string vcodec = "h264";     // h264|hevc|av1
//     int crf = 23;                     // quality knob
//     std::string preset = "medium";   // x264/x265/aom preset
//     int out_w = 0;                    // 0 keeps source width
//     int out_h = 0;                    // 0 keeps source height
//     std::string a_bitrate = "160k";  // AAC audio bitrate
// };

// static void fail(const std::string& msg, int err = 0) {
//     if (err) {
//         char buf[256];
//         av_strerror(err, buf, sizeof(buf));
//         std::cerr << "Error: " << msg << ": [" << err << "] " << buf << " ";
//     } else {
//         std::cerr << "Error: " << msg << " ";
//     }
//     std::exit(1);
// }

// static AVCodecID choose_vcodec_id(const std::string& name) {
//     if (name == "h264") return AV_CODEC_ID_H264;
//     if (name == "hevc" || name == "h265") return AV_CODEC_ID_HEVC;
//     if (name == "av1")  return AV_CODEC_ID_AV1;
//     fail("Unsupported --codec: " + name);
//     return AV_CODEC_ID_NONE;
// }

// static void parse_scale(const std::string& s, int& w, int& h) {
//     if (s.empty()) return;
//     int x = (int)s.find('x');
//     if (x <= 0 || x == (int)s.size()-1) fail("--scale expects WxH, e.g., 1280x720");
//     w = std::stoi(s.substr(0, x));
//     h = std::stoi(s.substr(x+1));
// }

// static int64_t parse_bitrate(const std::string& s){
//     if (s.empty()) return 160000;
//     char unit = s.back();
//     std::string num = (unit=='k'||unit=='K'||unit=='m'||unit=='M') ? s.substr(0, s.size()-1) : s;
//     long long base = 1000;
//     long long v = std::stoll(num);
//     if (unit=='k'||unit=='K') v *= base;
//     else if (unit=='m'||unit=='M') v *= (base*base);
//     return (int64_t)v;
// }

// static Options parse_args(int argc, char** argv) {
//     if (argc < 3) {
//         std::cerr << "Usage: " << argv[0] << " <input> <output> [--codec h264|hevc|av1] [--crf N] [--preset medium] [--scale WxH] [--ab 160k]";
//         std::exit(2);
//     }
//     Options o; o.in = argv[1]; o.out = argv[2];
//     for (int i=3; i<argc; ++i) {
//         std::string a = argv[i];
//         auto get = [&](const char* flag) -> std::optional<std::string> {
//             if (a == flag && i+1 < argc) return std::string(argv[++i]);
//             return std::nullopt;
//         };
//         if (auto v = get("--codec"))  o.vcodec = *v;
//         else if (auto v = get("--crf")) o.crf = std::stoi(*v);
//         else if (auto v = get("--preset")) o.preset = *v;
//         else if (auto v = get("--scale")) parse_scale(*v, o.out_w, o.out_h);
//         else if (auto v = get("--ab")) o.a_bitrate = *v;
//         else fail("Unknown arg: " + a);
//     }
//     return o;
// }

// static AVPixelFormat pick_pix_fmt(const AVCodec* enc) {
//     // Prefer yuv420p for broad compatibility
//     const enum AVPixelFormat *p = enc->pix_fmts;
//     if (!p) return AV_PIX_FMT_YUV420P; // some encoders don't expose; assume
//     for (; *p != AV_PIX_FMT_NONE; ++p) {
//         if (*p == AV_PIX_FMT_YUV420P) return *p;
//     }
//     return enc->pix_fmts[0];
// }

// static AVSampleFormat pick_sample_fmt(const AVCodec* enc) {
//     const enum AVSampleFormat* p = enc->sample_fmts;
//     if (!p) return AV_SAMPLE_FMT_FLTP; // AAC usually
//     for (; *p != AV_SAMPLE_FMT_NONE; ++p) {
//         if (*p == AV_SAMPLE_FMT_FLTP) return *p;
//     }
//     return enc->sample_fmts[0];
// }

// int main(int argc, char** argv) {
//     av_log_set_level(AV_LOG_ERROR);
//     Options opt = parse_args(argc, argv);

//     int ret = 0;
//     AVFormatContext* ifmt = nullptr;
//     if ((ret = avformat_open_input(&ifmt, opt.in.c_str(), nullptr, nullptr)) < 0)
//         fail("avformat_open_input", ret);
//     if ((ret = avformat_find_stream_info(ifmt, nullptr)) < 0)
//         fail("avformat_find_stream_info", ret);

//     int v_in = av_find_best_stream(ifmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
//     if (v_in < 0) fail("No video stream found");
//     int a_in = av_find_best_stream(ifmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);

//     AVStream* vst_in = ifmt->streams[v_in];
//     AVStream* ast_in = a_in >= 0 ? ifmt->streams[a_in] : nullptr;

//     // --- open decoders ---
//     const AVCodec* vdec = avcodec_find_decoder(vst_in->codecpar->codec_id);
//     if (!vdec) fail("Video decoder not found");
//     AVCodecContext* vdec_ctx = avcodec_alloc_context3(vdec);
//     if (!vdec_ctx) fail("alloc vdec ctx");
//     if ((ret = avcodec_parameters_to_context(vdec_ctx, vst_in->codecpar)) < 0)
//         fail("parameters_to_context (video)", ret);
//     if ((ret = avcodec_open2(vdec_ctx, vdec, nullptr)) < 0)
//         fail("open video decoder", ret);

//     AVCodecContext* adec_ctx = nullptr;
//     if (ast_in) {
//         const AVCodec* adec = avcodec_find_decoder(ast_in->codecpar->codec_id);
//         if (!adec) fail("Audio decoder not found");
//         adec_ctx = avcodec_alloc_context3(adec);
//         if (!adec_ctx) fail("alloc adec ctx");
//         if ((ret = avcodec_parameters_to_context(adec_ctx, ast_in->codecpar)) < 0)
//             fail("parameters_to_context (audio)", ret);
//         if ((ret = avcodec_open2(adec_ctx, adec, nullptr)) < 0)
//             fail("open audio decoder", ret);
//     }

//     // --- create output ---
//     AVFormatContext* ofmt = nullptr;
//     if ((ret = avformat_alloc_output_context2(&ofmt, nullptr, nullptr, opt.out.c_str())) < 0)
//         fail("alloc_output_context2", ret);

//     // VIDEO ENCODER
//     AVCodecID vcodec_id = choose_vcodec_id(opt.vcodec);
//     const AVCodec* venc = avcodec_find_encoder(vcodec_id);
//     if (!venc) fail("Video encoder not found (is your FFmpeg built with libx264/libx265/libaom?)");
//     AVStream* vst_out = avformat_new_stream(ofmt, nullptr);
//     if (!vst_out) fail("new video stream");
//     AVCodecContext* venc_ctx = avcodec_alloc_context3(venc);
//     if (!venc_ctx) fail("alloc venc ctx");

//     int src_w = vdec_ctx->width;
//     int src_h = vdec_ctx->height;
//     int out_w = opt.out_w > 0 ? opt.out_w : src_w;
//     int out_h = opt.out_h > 0 ? opt.out_h : src_h;

//     // keep aspect if one dim is 0
//     if (opt.out_w > 0 && opt.out_h == 0) {
//         out_h = (int)((int64_t)src_h * opt.out_w / src_w) & ~1; // even
//     } else if (opt.out_h > 0 && opt.out_w == 0) {
//         out_w = (int)((int64_t)src_w * opt.out_h / src_h) & ~1;
//     }
//     // enforce even dimensions for yuv420p
//     out_w &= ~1; out_h &= ~1; if (out_w <=0 || out_h <=0) fail("Invalid output size");

//     AVRational fr = av_guess_frame_rate(ifmt, vst_in, nullptr);
//     if (fr.num <= 0 || fr.den <= 0) fr = AVRational{vst_in->avg_frame_rate.num, vst_in->avg_frame_rate.den};
//     if (fr.num <= 0 || fr.den <= 0) fr = AVRational{30,1};

//     venc_ctx->codec_id = vcodec_id;
//     venc_ctx->width = out_w;
//     venc_ctx->height = out_h;
//     venc_ctx->time_base = av_inv_q(fr);
//     venc_ctx->framerate = fr;
//     venc_ctx->gop_size = fr.num ? fr.num : 60;
//     venc_ctx->max_b_frames = 2;
//     venc_ctx->pix_fmt = pick_pix_fmt(venc);

//     if (ofmt->oformat->flags & AVFMT_GLOBALHEADER)
//         venc_ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

//     // set CRF & preset if supported
//     if (vcodec_id == AV_CODEC_ID_H264 || vcodec_id == AV_CODEC_ID_HEVC || vcodec_id == AV_CODEC_ID_AV1) {
//         av_opt_set_int(venc_ctx->priv_data, "crf", opt.crf, 0);
//         av_opt_set(venc_ctx->priv_data, "preset", opt.preset.c_str(), 0);
//     }

//     if ((ret = avcodec_open2(venc_ctx, venc, nullptr)) < 0)
//         fail("open video encoder", ret);
//     if ((ret = avcodec_parameters_from_context(vst_out->codecpar, venc_ctx)) < 0)
//         fail("params_from_ctx video", ret);
//     vst_out->time_base = venc_ctx->time_base;

//     // AUDIO ENCODER (AAC)
//     AVStream* ast_out = nullptr;
//     AVCodecContext* aenc_ctx = nullptr;
//     SwrContext* swr = nullptr;
//     AVFrame* a_swr_frame = nullptr;

//     if (adec_ctx) {
//         const AVCodec* aenc = avcodec_find_encoder(AV_CODEC_ID_AAC);
//         if (!aenc) fail("AAC encoder not found");
//         ast_out = avformat_new_stream(ofmt, nullptr);
//         if (!ast_out) fail("new audio stream");
//         aenc_ctx = avcodec_alloc_context3(aenc);
//         if (!aenc_ctx) fail("alloc aenc ctx");

//         // Use 48k for compatibility
//         aenc_ctx->sample_rate = adec_ctx->sample_rate > 0 ? adec_ctx->sample_rate : 48000;
//         if (aenc_ctx->sample_rate % 1000 != 0) aenc_ctx->sample_rate = 48000; // normalize unusual rates

//         // channel layout (FFmpeg 5+ uses AVChannelLayout)
//         if (adec_ctx->ch_layout.nb_channels == 0) {
//             if (ast_in->codecpar && ast_in->codecpar->ch_layout.nb_channels > 0) {
//                 av_channel_layout_copy(&adec_ctx->ch_layout, &ast_in->codecpar->ch_layout);
//             } else {
//                 av_channel_layout_default(&adec_ctx->ch_layout, 2); // fallback stereo
//             }
//         }
//         if ((ret = av_channel_layout_copy(&aenc_ctx->ch_layout, &adec_ctx->ch_layout)) < 0)
//             fail("copy ch_layout adec->aenc", ret);

//         aenc_ctx->sample_fmt = pick_sample_fmt(aenc);
//         aenc_ctx->bit_rate = parse_bitrate(opt.a_bitrate);
//         aenc_ctx->time_base = AVRational{1, aenc_ctx->sample_rate};

//         if (ofmt->oformat->flags & AVFMT_GLOBALHEADER)
//             aenc_ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

//         if ((ret = avcodec_open2(aenc_ctx, aenc, nullptr)) < 0)
//             fail("open audio encoder", ret);
//         if ((ret = avcodec_parameters_from_context(ast_out->codecpar, aenc_ctx)) < 0)
//             fail("params_from_ctx audio", ret);
//         ast_out->time_base = AVRational{1, aenc_ctx->sample_rate};

//         // SWR init
//         // swr = swr_alloc_set_opts2(
//         //     nullptr,
//         //     &aenc_ctx->ch_layout,
//         //     aenc_ctx->sample_fmt,
//         //     aenc_ctx->sample_rate,
//         //     &adec_ctx->ch_layout,
//         //     adec_ctx->sample_fmt,
//         //     adec_ctx->sample_rate,
//         //     0, nullptr);
//         // if (!swr) fail("swr_alloc_set_opts2");
//         // if ((ret = swr_init(swr)) < 0) fail("swr_init", ret);
//         // SWR init (FFmpeg 5+): swr_alloc_set_opts2 returns int and writes into &swr
//         ret = swr_alloc_set_opts2(
//             &swr,                       // <— perhatikan: &swr (SwrContext**)
//             &aenc_ctx->ch_layout,
//             aenc_ctx->sample_fmt,
//             aenc_ctx->sample_rate,
//             &adec_ctx->ch_layout,
//             adec_ctx->sample_fmt,
//             adec_ctx->sample_rate,
//             0, nullptr);
//         if (ret < 0 || !swr) fail("swr_alloc_set_opts2", ret);
//         if ((ret = swr_init(swr)) < 0) fail("swr_init", ret);


//         a_swr_frame = av_frame_alloc();
//         if (!a_swr_frame) fail("alloc a_swr_frame");
//         a_swr_frame->nb_samples = aenc_ctx->frame_size > 0 ? aenc_ctx->frame_size : 1024;
//         a_swr_frame->format = aenc_ctx->sample_fmt;
//         a_swr_frame->sample_rate = aenc_ctx->sample_rate;
//         if ((ret = av_channel_layout_copy(&a_swr_frame->ch_layout, &aenc_ctx->ch_layout)) < 0)
//             fail("copy ch_layout", ret);
//         if ((ret = av_frame_get_buffer(a_swr_frame, 0)) < 0)
//             fail("a_swr_frame get_buffer", ret);
//     }

//     // SWS for video (scale/convert)
//     SwsContext* sws = sws_getContext(
//         vdec_ctx->width, vdec_ctx->height, vdec_ctx->pix_fmt,
//         out_w, out_h, venc_ctx->pix_fmt,
//         SWS_BILINEAR, nullptr, nullptr, nullptr);
//     if (!sws) fail("sws_getContext");

//     AVFrame* v_frame_yuv = av_frame_alloc();
//     if (!v_frame_yuv) fail("alloc v_frame_yuv");
//     v_frame_yuv->format = venc_ctx->pix_fmt;
//     v_frame_yuv->width = out_w;
//     v_frame_yuv->height = out_h;
//     if ((ret = av_frame_get_buffer(v_frame_yuv, 32)) < 0)
//         fail("v_frame_yuv get_buffer", ret);

//     // open output file
//     if (!(ofmt->oformat->flags & AVFMT_NOFILE)) {
//         if ((ret = avio_open(&ofmt->pb, opt.out.c_str(), AVIO_FLAG_WRITE)) < 0)
//             fail("avio_open", ret);
//     }

//     if ((ret = avformat_write_header(ofmt, nullptr)) < 0)
//         fail("write_header", ret);

//     AVPacket* ipkt = av_packet_alloc();
//     AVPacket* opkt = av_packet_alloc();
//     AVFrame* vfrm = av_frame_alloc();
//     AVFrame* afrm = av_frame_alloc();
//     if (!ipkt || !opkt || !vfrm || !afrm) fail("alloc packets/frames");

//     int64_t a_next_pts = 0; // in encoder time_base (1/sample_rate)

//     auto encode_and_write_video = [&](AVFrame* f){
//         if ((ret = avcodec_send_frame(venc_ctx, f)) < 0) fail("send_frame video", ret);
//         while (true) {
//             ret = avcodec_receive_packet(venc_ctx, opkt);
//             if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
//             if (ret < 0) fail("receive_packet video", ret);
//             av_packet_rescale_ts(opkt, venc_ctx->time_base, vst_out->time_base);
//             opkt->stream_index = vst_out->index;
//             if ((ret = av_interleaved_write_frame(ofmt, opkt)) < 0)
//                 fail("write video packet", ret);
//             av_packet_unref(opkt);
//         }
//     };

//     auto encode_and_write_audio = [&](AVFrame* f){
//         if ((ret = avcodec_send_frame(aenc_ctx, f)) < 0) fail("send_frame audio", ret);
//         while (true) {
//             ret = avcodec_receive_packet(aenc_ctx, opkt);
//             if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
//             if (ret < 0) fail("receive_packet audio", ret);
//             av_packet_rescale_ts(opkt, aenc_ctx->time_base, ast_out->time_base);
//             opkt->stream_index = ast_out->index;
//             if ((ret = av_interleaved_write_frame(ofmt, opkt)) < 0)
//                 fail("write audio packet", ret);
//             av_packet_unref(opkt);
//         }
//     };

//     auto push_swr_and_encode = [&](const AVFrame* src){
//         // Convert src -> a_swr_frame (encoder fmt). We may need multiple calls if delay is big.
//         int dst_nb = av_rescale_rnd(
//             swr_get_delay(swr, adec_ctx->sample_rate) + src->nb_samples,
//             aenc_ctx->sample_rate, adec_ctx->sample_rate, AV_ROUND_UP);

//         if (dst_nb != a_swr_frame->nb_samples) {
//             av_frame_unref(a_swr_frame);
//             a_swr_frame->nb_samples = dst_nb;
//             a_swr_frame->format = aenc_ctx->sample_fmt;
//             a_swr_frame->sample_rate = aenc_ctx->sample_rate;
//             av_channel_layout_copy(&a_swr_frame->ch_layout, &aenc_ctx->ch_layout);
//             if ((ret = av_frame_get_buffer(a_swr_frame, 0)) < 0)
//                 fail("a_swr_frame re-get_buffer", ret);
//         }

//         int out_nb = swr_convert(swr,
//                                  a_swr_frame->data, a_swr_frame->nb_samples,
//                                  (const uint8_t**)src->data, src->nb_samples);
//         if (out_nb < 0) fail("swr_convert", out_nb);
//         a_swr_frame->nb_samples = out_nb;
//         a_swr_frame->pts = a_next_pts;
//         a_next_pts += out_nb; // time_base = 1/sample_rate
//         encode_and_write_audio(a_swr_frame);
//         av_frame_unref(a_swr_frame);
//     };

//     // int64_t v_next_pts = 0;  // PTS video di time_base encoder (1/framerate)

//     // Read/process loop
//     while ((ret = av_read_frame(ifmt, ipkt)) >= 0) {
//         if (ipkt->stream_index == v_in) {
//             if ((ret = avcodec_send_packet(vdec_ctx, ipkt)) < 0)
//                 fail("send_packet vdec", ret);
//             while (true) {
//                 ret = avcodec_receive_frame(vdec_ctx, vfrm);
//                 if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
//                 if (ret < 0) fail("receive_frame vdec", ret);

//                 // scale/convert -> v_frame_yuv
//                 if ((ret = av_frame_make_writable(v_frame_yuv)) < 0)
//                     fail("make_writable yuv", ret);

//                 sws_scale(sws,
//                           vfrm->data, vfrm->linesize,
//                           0, vdec_ctx->height,
//                           v_frame_yuv->data, v_frame_yuv->linesize);

//                 // set PTS in encoder time_base
//                 int64_t src_pts = (vfrm->pts == AV_NOPTS_VALUE) ? 0 : vfrm->pts;
//                 v_frame_yuv->pts = av_rescale_q(src_pts, vst_in->time_base, venc_ctx->time_base);
//                 // v_frame_yuv->pts = v_next_pts++; 

//                 encode_and_write_video(v_frame_yuv);
//                 av_frame_unref(vfrm);
//             }
//         } else if (ast_in && ipkt->stream_index == a_in) {
//             if ((ret = avcodec_send_packet(adec_ctx, ipkt)) < 0)
//                 fail("send_packet adec", ret);
//             while (true) {
//                 ret = avcodec_receive_frame(adec_ctx, afrm);
//                 if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
//                 if (ret < 0) fail("receive_frame adec", ret);

//                 // resample -> encoder fmt & feed encoder
//                 push_swr_and_encode(afrm);
//                 av_frame_unref(afrm);
//             }
//         }
//         av_packet_unref(ipkt);
//     }

//     // flush video
//     encode_and_write_video(nullptr);
//     // flush audio
//     if (aenc_ctx) encode_and_write_audio(nullptr);

//     if ((ret = av_write_trailer(ofmt)) < 0)
//         fail("write_trailer", ret);

//     // cleanup
//     av_frame_free(&v_frame_yuv);
//     av_frame_free(&vfrm);
//     av_frame_free(&afrm);
//     av_frame_free(&a_swr_frame);

//     sws_freeContext(sws);
//     if (swr) swr_free(&swr);

//     avcodec_free_context(&vdec_ctx);
//     if (adec_ctx) avcodec_free_context(&adec_ctx);
//     avcodec_free_context(&venc_ctx);
//     if (aenc_ctx) avcodec_free_context(&aenc_ctx);

//     if (!(ofmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&ofmt->pb);
//     avformat_free_context(ofmt);
//     avformat_close_input(&ifmt);

//     std::cout << "Done: " << opt.out << " ";
//     return 0;
// }



// vcompress.cpp — Minimal-yet-correct FFmpeg-based video compressor in C++
// - Transcodes video to H.264 (libx264), H.265 (libx265) or AV1 (libaom-av1)
// - CRF-based quality (smaller file ≈ higher CRF; default 23 for H.264)
// - Preset controls speed/efficiency (ultrafast … placebo; default medium)
// - Optional scaling; defaults to keeping source resolution
// - Audio: encodes to AAC (transparent ~160–192 kbps) to maximize compatibility
// - Container chosen from output extension (e.g., .mp4, .mkv, .webm)
//
// Build (Linux/Arch examples):
//   sudo pacman -S ffmpeg
//   g++ -std=c++17 vcompress.cpp -o vcompress \
//       $(pkg-config --cflags --libs libavformat libavcodec libswscale libswresample libavutil)
//
// Usage:
//   ./vcompress input.mp4 output.mp4 \
//       --codec h264|hevc|av1 \
//       --crf 23 \
//       --preset medium \
//       --scale 0x0       # keep original (WxH like 1280x720 to scale)
//       --ab 160k         # audio bitrate (aac)
//
// Notes:
// - Requires FFmpeg ≥ 5 (uses AVChannelLayout API). Tested with 6/7 APIs.
// - For H.264/H.265 you’ll likely need libx264/libx265 enabled in your FFmpeg build.
// - This code aims to be compact but correct; error-handling is explicit.

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>
#include <libavutil/rational.h>
#include <libavutil/imgutils.h>
#include <libavutil/audio_fifo.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <optional>
#include <iostream>

struct Options {
    std::string in, out;
    std::string vcodec = "h264";     // h264|hevc|av1
    int crf = 23;                     // quality knob
    std::string preset = "medium";   // x264/x265/aom preset
    int out_w = 0;                    // 0 keeps source width
    int out_h = 0;                    // 0 keeps source height
    std::string a_bitrate = "160k";  // AAC audio bitrate
};

static void fail(const std::string& msg, int err = 0) {
    if (err) {
        char buf[256];
        av_strerror(err, buf, sizeof(buf));
        std::cerr << "Error: " << msg << ": [" << err << "] " << buf << " ";
    } else {
        std::cerr << "Error: " << msg << " ";
    }
    std::exit(1);
}

static AVCodecID choose_vcodec_id(const std::string& name) {
    if (name == "h264") return AV_CODEC_ID_H264;
    if (name == "hevc" || name == "h265") return AV_CODEC_ID_HEVC;
    if (name == "av1")  return AV_CODEC_ID_AV1;
    fail("Unsupported --codec: " + name);
    return AV_CODEC_ID_NONE;
}

static void parse_scale(const std::string& s, int& w, int& h) {
    if (s.empty()) return;
    int x = (int)s.find('x');
    if (x <= 0 || x == (int)s.size()-1) fail("--scale expects WxH, e.g., 1280x720");
    w = std::stoi(s.substr(0, x));
    h = std::stoi(s.substr(x+1));
}

static int64_t parse_bitrate(const std::string& s){
    if (s.empty()) return 160000;
    char unit = s.back();
    std::string num = (unit=='k'||unit=='K'||unit=='m'||unit=='M') ? s.substr(0, s.size()-1) : s;
    long long base = 1000;
    long long v = std::stoll(num);
    if (unit=='k'||unit=='K') v *= base;
    else if (unit=='m'||unit=='M') v *= (base*base);
    return (int64_t)v;
}

static Options parse_args(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Usage: " << argv[0] << " <input> <output> [--codec h264|hevc|av1] [--crf N] [--preset medium] [--scale WxH] [--ab 160k] ";
        std::exit(2);
    }
    Options o; o.in = argv[1]; o.out = argv[2];
    for (int i=3; i<argc; ++i) {
        std::string a = argv[i];
        auto get = [&](const char* flag) -> std::optional<std::string> {
            if (a == flag && i+1 < argc) return std::string(argv[++i]);
            return std::nullopt;
        };
        if (auto v = get("--codec"))  o.vcodec = *v;
        else if (auto v = get("--crf")) o.crf = std::stoi(*v);
        else if (auto v = get("--preset")) o.preset = *v;
        else if (auto v = get("--scale")) parse_scale(*v, o.out_w, o.out_h);
        else if (auto v = get("--ab")) o.a_bitrate = *v;
        else fail("Unknown arg: " + a);
    }
    return o;
}

static AVPixelFormat pick_pix_fmt(const AVCodec* enc) {
    // Prefer yuv420p for broad compatibility
    const enum AVPixelFormat *p = enc->pix_fmts;
    if (!p) return AV_PIX_FMT_YUV420P; // some encoders don't expose; assume
    for (; *p != AV_PIX_FMT_NONE; ++p) {
        if (*p == AV_PIX_FMT_YUV420P) return *p;
    }
    return enc->pix_fmts[0];
}

static AVSampleFormat pick_sample_fmt(const AVCodec* enc) {
    const enum AVSampleFormat* p = enc->sample_fmts;
    if (!p) return AV_SAMPLE_FMT_FLTP; // AAC usually
    for (; *p != AV_SAMPLE_FMT_NONE; ++p) {
        if (*p == AV_SAMPLE_FMT_FLTP) return *p;
    }
    return enc->sample_fmts[0];
}

int main(int argc, char** argv) {
    av_log_set_level(AV_LOG_ERROR);
    Options opt = parse_args(argc, argv);

    int ret = 0;
    AVFormatContext* ifmt = nullptr;
    if ((ret = avformat_open_input(&ifmt, opt.in.c_str(), nullptr, nullptr)) < 0)
        fail("avformat_open_input", ret);
    if ((ret = avformat_find_stream_info(ifmt, nullptr)) < 0)
        fail("avformat_find_stream_info", ret);

    int v_in = av_find_best_stream(ifmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (v_in < 0) fail("No video stream found");
    int a_in = av_find_best_stream(ifmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);

    AVStream* vst_in = ifmt->streams[v_in];
    AVStream* ast_in = a_in >= 0 ? ifmt->streams[a_in] : nullptr;

    // --- open decoders ---
    const AVCodec* vdec = avcodec_find_decoder(vst_in->codecpar->codec_id);
    if (!vdec) fail("Video decoder not found");
    AVCodecContext* vdec_ctx = avcodec_alloc_context3(vdec);
    if (!vdec_ctx) fail("alloc vdec ctx");
    if ((ret = avcodec_parameters_to_context(vdec_ctx, vst_in->codecpar)) < 0)
        fail("parameters_to_context (video)", ret);
    if ((ret = avcodec_open2(vdec_ctx, vdec, nullptr)) < 0)
        fail("open video decoder", ret);

    AVCodecContext* adec_ctx = nullptr;
    if (ast_in) {
        const AVCodec* adec = avcodec_find_decoder(ast_in->codecpar->codec_id);
        if (!adec) fail("Audio decoder not found");
        adec_ctx = avcodec_alloc_context3(adec);
        if (!adec_ctx) fail("alloc adec ctx");
        if ((ret = avcodec_parameters_to_context(adec_ctx, ast_in->codecpar)) < 0)
            fail("parameters_to_context (audio)", ret);
        if ((ret = avcodec_open2(adec_ctx, adec, nullptr)) < 0)
            fail("open audio decoder", ret);
    }

    // --- create output ---
    AVFormatContext* ofmt = nullptr;
    if ((ret = avformat_alloc_output_context2(&ofmt, nullptr, nullptr, opt.out.c_str())) < 0)
        fail("alloc_output_context2", ret);

    // VIDEO ENCODER
    AVCodecID vcodec_id = choose_vcodec_id(opt.vcodec);
    const AVCodec* venc = avcodec_find_encoder(vcodec_id);
    if (!venc) fail("Video encoder not found (is your FFmpeg built with libx264/libx265/libaom?)");
    AVStream* vst_out = avformat_new_stream(ofmt, nullptr);
    if (!vst_out) fail("new video stream");
    AVCodecContext* venc_ctx = avcodec_alloc_context3(venc);
    if (!venc_ctx) fail("alloc venc ctx");

    int src_w = vdec_ctx->width;
    int src_h = vdec_ctx->height;
    int out_w = opt.out_w > 0 ? opt.out_w : src_w;
    int out_h = opt.out_h > 0 ? opt.out_h : src_h;

    // keep aspect if one dim is 0
    if (opt.out_w > 0 && opt.out_h == 0) {
        out_h = (int)((int64_t)src_h * opt.out_w / src_w) & ~1; // even
    } else if (opt.out_h > 0 && opt.out_w == 0) {
        out_w = (int)((int64_t)src_w * opt.out_h / src_h) & ~1;
    }
    // enforce even dimensions for yuv420p
    out_w &= ~1; out_h &= ~1; if (out_w <=0 || out_h <=0) fail("Invalid output size");

    AVRational fr = av_guess_frame_rate(ifmt, vst_in, nullptr);
    if (fr.num <= 0 || fr.den <= 0) fr = AVRational{vst_in->avg_frame_rate.num, vst_in->avg_frame_rate.den};
    if (fr.num <= 0 || fr.den <= 0) fr = AVRational{30,1};

    venc_ctx->codec_id = vcodec_id;
    venc_ctx->width = out_w;
    venc_ctx->height = out_h;
    venc_ctx->time_base = av_inv_q(fr);
    venc_ctx->framerate = fr;
    venc_ctx->gop_size = fr.num ? fr.num : 60;
    venc_ctx->max_b_frames = 0;
    venc_ctx->pix_fmt = pick_pix_fmt(venc);

    if (ofmt->oformat->flags & AVFMT_GLOBALHEADER)
        venc_ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    // set CRF & preset if supported
    if (vcodec_id == AV_CODEC_ID_H264 || vcodec_id == AV_CODEC_ID_HEVC || vcodec_id == AV_CODEC_ID_AV1) {
        av_opt_set_int(venc_ctx->priv_data, "crf", opt.crf, 0);
        av_opt_set(venc_ctx->priv_data, "preset", opt.preset.c_str(), 0);
    }

    if ((ret = avcodec_open2(venc_ctx, venc, nullptr)) < 0)
        fail("open video encoder", ret);
    if ((ret = avcodec_parameters_from_context(vst_out->codecpar, venc_ctx)) < 0)
        fail("params_from_ctx video", ret);
    vst_out->time_base = venc_ctx->time_base;

    // AUDIO ENCODER (AAC)
    AVStream* ast_out = nullptr;
    AVCodecContext* aenc_ctx = nullptr;
    SwrContext* swr = nullptr;
    AVFrame* a_swr_frame = nullptr;
    AVAudioFifo* a_fifo = nullptr;
    AVFrame* a_enc_frame = nullptr;

    if (adec_ctx) {
        const AVCodec* aenc = avcodec_find_encoder(AV_CODEC_ID_AAC);
        if (!aenc) fail("AAC encoder not found");
        ast_out = avformat_new_stream(ofmt, nullptr);
        if (!ast_out) fail("new audio stream");
        aenc_ctx = avcodec_alloc_context3(aenc);
        if (!aenc_ctx) fail("alloc aenc ctx");

        // Use 48k for compatibility
        aenc_ctx->sample_rate = adec_ctx->sample_rate > 0 ? adec_ctx->sample_rate : 48000;
        if (aenc_ctx->sample_rate % 1000 != 0) aenc_ctx->sample_rate = 48000; // normalize unusual rates

        // channel layout (FFmpeg 5+ uses AVChannelLayout)
        if (adec_ctx->ch_layout.nb_channels == 0) {
            if (ast_in->codecpar && ast_in->codecpar->ch_layout.nb_channels > 0) {
                av_channel_layout_copy(&adec_ctx->ch_layout, &ast_in->codecpar->ch_layout);
            } else {
                av_channel_layout_default(&adec_ctx->ch_layout, 2); // fallback stereo
            }
        }
        if ((ret = av_channel_layout_copy(&aenc_ctx->ch_layout, &adec_ctx->ch_layout)) < 0)
            fail("copy ch_layout adec->aenc", ret);

        aenc_ctx->sample_fmt = pick_sample_fmt(aenc);
        aenc_ctx->bit_rate = parse_bitrate(opt.a_bitrate);
        aenc_ctx->time_base = AVRational{1, aenc_ctx->sample_rate};

        if (ofmt->oformat->flags & AVFMT_GLOBALHEADER)
            aenc_ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

        if ((ret = avcodec_open2(aenc_ctx, aenc, nullptr)) < 0)
            fail("open audio encoder", ret);
        if ((ret = avcodec_parameters_from_context(ast_out->codecpar, aenc_ctx)) < 0)
            fail("params_from_ctx audio", ret);
        ast_out->time_base = AVRational{1, aenc_ctx->sample_rate};

        // Allocate audio FIFO and fixed-size encoder frame (AAC frame_size ~1024)
        a_fifo = av_audio_fifo_alloc(aenc_ctx->sample_fmt, aenc_ctx->ch_layout.nb_channels, aenc_ctx->frame_size * 20);
        if (!a_fifo) fail("av_audio_fifo_alloc");
        a_enc_frame = av_frame_alloc();
        if (!a_enc_frame) fail("alloc a_enc_frame");
        a_enc_frame->nb_samples  = aenc_ctx->frame_size;
        a_enc_frame->format      = aenc_ctx->sample_fmt;
        a_enc_frame->sample_rate = aenc_ctx->sample_rate;
        if ((ret = av_channel_layout_copy(&a_enc_frame->ch_layout, &aenc_ctx->ch_layout)) < 0)
            fail("copy ch_layout enc_frame", ret);
        if ((ret = av_frame_get_buffer(a_enc_frame, 0)) < 0)
            fail("a_enc_frame get_buffer", ret);

        // SWR init (FFmpeg 5+): swr_alloc_set_opts2 returns int and fills &swr
        ret = swr_alloc_set_opts2(
            &swr,
            &aenc_ctx->ch_layout,
            aenc_ctx->sample_fmt,
            aenc_ctx->sample_rate,
            &adec_ctx->ch_layout,
            adec_ctx->sample_fmt,
            adec_ctx->sample_rate,
            0, nullptr);
        if (ret < 0 || !swr) fail("swr_alloc_set_opts2", ret);
        if ((ret = swr_init(swr)) < 0) fail("swr_init", ret);

        a_swr_frame = av_frame_alloc();
        if (!a_swr_frame) fail("alloc a_swr_frame");
        a_swr_frame->nb_samples = aenc_ctx->frame_size > 0 ? aenc_ctx->frame_size : 1024;
        a_swr_frame->format = aenc_ctx->sample_fmt;
        a_swr_frame->sample_rate = aenc_ctx->sample_rate;
        if ((ret = av_channel_layout_copy(&a_swr_frame->ch_layout, &aenc_ctx->ch_layout)) < 0)
            fail("copy ch_layout", ret);
        if ((ret = av_frame_get_buffer(a_swr_frame, 0)) < 0)
            fail("a_swr_frame get_buffer", ret);
    }

    // SWS for video (scale/convert)
    SwsContext* sws = sws_getContext(
        vdec_ctx->width, vdec_ctx->height, vdec_ctx->pix_fmt,
        out_w, out_h, venc_ctx->pix_fmt,
        SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws) fail("sws_getContext");

    AVFrame* v_frame_yuv = av_frame_alloc();
    if (!v_frame_yuv) fail("alloc v_frame_yuv");
    v_frame_yuv->format = venc_ctx->pix_fmt;
    v_frame_yuv->width = out_w;
    v_frame_yuv->height = out_h;
    if ((ret = av_frame_get_buffer(v_frame_yuv, 32)) < 0)
        fail("v_frame_yuv get_buffer", ret);

    // open output file
    if (!(ofmt->oformat->flags & AVFMT_NOFILE)) {
        if ((ret = avio_open(&ofmt->pb, opt.out.c_str(), AVIO_FLAG_WRITE)) < 0)
            fail("avio_open", ret);
    }

    if ((ret = avformat_write_header(ofmt, nullptr)) < 0)
        fail("write_header", ret);

    AVPacket* ipkt = av_packet_alloc();
    AVPacket* opkt = av_packet_alloc();
    AVFrame* vfrm = av_frame_alloc();
    AVFrame* afrm = av_frame_alloc();
    if (!ipkt || !opkt || !vfrm || !afrm) fail("alloc packets/frames");

    int64_t a_next_pts = 0; // in encoder time_base (1/sample_rate)

    auto encode_and_write_video = [&](AVFrame* f){
        if ((ret = avcodec_send_frame(venc_ctx, f)) < 0) fail("send_frame video", ret);
        while (true) {
            ret = avcodec_receive_packet(venc_ctx, opkt);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
            if (ret < 0) fail("receive_packet video", ret);
            if (opkt->duration <= 0) opkt->duration = 1; // safety for muxers
            av_packet_rescale_ts(opkt, venc_ctx->time_base, vst_out->time_base);
            opkt->stream_index = vst_out->index;
            if ((ret = av_interleaved_write_frame(ofmt, opkt)) < 0)
                fail("write video packet", ret);
            av_packet_unref(opkt);
        }
    };

    auto encode_and_write_audio = [&](AVFrame* f){
        if ((ret = avcodec_send_frame(aenc_ctx, f)) < 0) fail("send_frame audio", ret);
        while (true) {
            ret = avcodec_receive_packet(aenc_ctx, opkt);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
            if (ret < 0) fail("receive_packet audio", ret);
            av_packet_rescale_ts(opkt, aenc_ctx->time_base, ast_out->time_base);
            opkt->stream_index = ast_out->index;
            if ((ret = av_interleaved_write_frame(ofmt, opkt)) < 0)
                fail("write audio packet", ret);
            av_packet_unref(opkt);
        }
    };

    auto push_swr_and_encode = [&](const AVFrame* src){
        // Convert src -> a_swr_frame (encoder fmt)
        int need = av_rescale_rnd(
            swr_get_delay(swr, adec_ctx->sample_rate) + src->nb_samples,
            aenc_ctx->sample_rate, adec_ctx->sample_rate, AV_ROUND_UP);
        if (need <= 0) need = aenc_ctx->frame_size;

        if (need > a_swr_frame->nb_samples) {
            av_frame_unref(a_swr_frame);
            a_swr_frame->nb_samples  = need;
            a_swr_frame->format      = aenc_ctx->sample_fmt;
            a_swr_frame->sample_rate = aenc_ctx->sample_rate;
            av_channel_layout_copy(&a_swr_frame->ch_layout, &aenc_ctx->ch_layout);
            if ((ret = av_frame_get_buffer(a_swr_frame, 0)) < 0)
                fail("a_swr_frame re-get_buffer", ret);
        }

        int got = swr_convert(swr,
                              a_swr_frame->data, a_swr_frame->nb_samples,
                              (const uint8_t**)src->data, src->nb_samples);
        if (got < 0) fail("swr_convert", got);

        // push to FIFO
        if (av_audio_fifo_realloc(a_fifo, av_audio_fifo_size(a_fifo) + got) < 0)
            fail("fifo realloc");
        if (av_audio_fifo_write(a_fifo, (void**)a_swr_frame->data, got) < got)
            fail("fifo write");

        // pull fixed-size frames to encoder
        while (av_audio_fifo_size(a_fifo) >= aenc_ctx->frame_size) {
            if ((ret = av_frame_make_writable(a_enc_frame)) < 0)
                fail("a_enc_frame writable", ret);
            a_enc_frame->nb_samples = aenc_ctx->frame_size; // ensure fixed frame size
            if (av_audio_fifo_read(a_fifo, (void**)a_enc_frame->data, aenc_ctx->frame_size) < aenc_ctx->frame_size)
                fail("fifo read");
            a_enc_frame->pts = a_next_pts;
            a_next_pts += aenc_ctx->frame_size;
            encode_and_write_audio(a_enc_frame);
            /* keep a_enc_frame allocated; do not unref */
        }
    };

    // PTS counters
    int64_t v_next_pts = 0;  // video PTS in encoder tb (1/framerate)

    // Read/process loop
    while ((ret = av_read_frame(ifmt, ipkt)) >= 0) {
        if (ipkt->stream_index == v_in) {
            if ((ret = avcodec_send_packet(vdec_ctx, ipkt)) < 0)
                fail("send_packet vdec", ret);
            while (true) {
                ret = avcodec_receive_frame(vdec_ctx, vfrm);
                if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
                if (ret < 0) fail("receive_frame vdec", ret);

                // scale/convert -> v_frame_yuv
                if ((ret = av_frame_make_writable(v_frame_yuv)) < 0)
                    fail("make_writable yuv", ret);

                sws_scale(sws,
                          vfrm->data, vfrm->linesize,
                          0, vdec_ctx->height,
                          v_frame_yuv->data, v_frame_yuv->linesize);

                // set PTS in encoder time_base
                v_frame_yuv->pts = v_next_pts++;

                encode_and_write_video(v_frame_yuv);
                av_frame_unref(vfrm);
            }
        } else if (ast_in && ipkt->stream_index == a_in) {
            if ((ret = avcodec_send_packet(adec_ctx, ipkt)) < 0)
                fail("send_packet adec", ret);
            while (true) {
                ret = avcodec_receive_frame(adec_ctx, afrm);
                if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
                if (ret < 0) fail("receive_frame adec", ret);

                // resample -> encoder fmt & feed encoder
                push_swr_and_encode(afrm);
                av_frame_unref(afrm);
            }
        }
        av_packet_unref(ipkt);
    }

    // flush video
    encode_and_write_video(nullptr);

    // drain resampler & FIFO, then flush audio encoder
    if (aenc_ctx) {
        while (true) {
            int got = swr_convert(swr, a_swr_frame->data, a_swr_frame->nb_samples, nullptr, 0);
            if (got < 0) fail("swr_convert flush", got);
            if (got == 0) break;
            if (av_audio_fifo_realloc(a_fifo, av_audio_fifo_size(a_fifo) + got) < 0)
                fail("fifo realloc");
            if (av_audio_fifo_write(a_fifo, (void**)a_swr_frame->data, got) < got)
                fail("fifo write");
            while (av_audio_fifo_size(a_fifo) >= aenc_ctx->frame_size) {
                if ((ret = av_frame_make_writable(a_enc_frame)) < 0)
                fail("a_enc_frame writable", ret);
            a_enc_frame->nb_samples = aenc_ctx->frame_size; // ensure fixed frame size
            if (av_audio_fifo_read(a_fifo, (void**)a_enc_frame->data, aenc_ctx->frame_size) < aenc_ctx->frame_size)
                fail("fifo read");
            a_enc_frame->pts = a_next_pts;
            a_next_pts += aenc_ctx->frame_size;
            encode_and_write_audio(a_enc_frame);
            /* keep a_enc_frame allocated; do not unref */
            }
        }
        int remain = av_audio_fifo_size(a_fifo);
        if (remain > 0) {
            if ((ret = av_frame_make_writable(a_enc_frame)) < 0)
                fail("a_enc_frame writable", ret);
            if (av_audio_fifo_read(a_fifo, (void**)a_enc_frame->data, remain) < remain)
                fail("fifo read remain");
            int bytes = av_get_bytes_per_sample((AVSampleFormat)a_enc_frame->format);
            for (int ch = 0; ch < aenc_ctx->ch_layout.nb_channels; ++ch) {
                memset(a_enc_frame->data[ch] + remain * bytes, 0,
                       (aenc_ctx->frame_size - remain) * bytes);
            }
            a_enc_frame->nb_samples = aenc_ctx->frame_size;
            a_enc_frame->pts = a_next_pts;
            a_next_pts += aenc_ctx->frame_size;
            encode_and_write_audio(a_enc_frame);
            av_frame_unref(a_enc_frame);
        }
        encode_and_write_audio(nullptr);
    }

    if ((ret = av_write_trailer(ofmt)) < 0)
        fail("write_trailer", ret);

    // cleanup
    av_frame_free(&v_frame_yuv);
    av_frame_free(&vfrm);
    av_frame_free(&afrm);
    av_frame_free(&a_swr_frame);
    if (a_fifo) av_audio_fifo_free(a_fifo);
    av_frame_free(&a_enc_frame);

    sws_freeContext(sws);
    if (swr) swr_free(&swr);

    avcodec_free_context(&vdec_ctx);
    if (adec_ctx) avcodec_free_context(&adec_ctx);
    avcodec_free_context(&venc_ctx);
    if (aenc_ctx) avcodec_free_context(&aenc_ctx);

    if (!(ofmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&ofmt->pb);
    avformat_free_context(ofmt);
    avformat_close_input(&ifmt);

    std::cout << "Done: " << opt.out << " ";
    return 0;
}
