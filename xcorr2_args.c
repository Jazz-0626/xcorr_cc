#include "xcorr2.h"
#include "xcorr2_args.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <getopt.h>
#include <ctype.h>

void strtrim(char *s) {
    char *p = s;

    while (*p) {
        if (isspace(*p)) {
            p++;
            continue;
        }

        *(s++) = *(p++);
    }

    *s = *p;
}

void apply_args(const struct st_xcorr_args *args, struct st_xcorr *xc) {
    int num_patches, num_valid_az;
    double prf[2];
    struct prm_handler m_prm = prm_open(args->m_prm);
    struct prm_handler s_prm = prm_open(args->s_prm);

    xc->m_path = strdup(prm_get_str(m_prm, "SLC_file"));
    strtrim(xc->m_path);
    xc->s_path = strdup(prm_get_str(s_prm, "SLC_file"));
    strtrim(xc->s_path);

    xc->m_nx = prm_get_int(m_prm, "num_rng_bins");
    num_patches = prm_get_int(m_prm, "num_patches");
    num_valid_az = prm_get_int(m_prm, "num_valid_az");
    xc->m_ny = num_patches * num_valid_az;

    xc->s_nx = prm_get_int(s_prm, "num_rng_bins");
    num_patches = prm_get_int(s_prm, "num_patches");
    num_valid_az = prm_get_int(s_prm, "num_valid_az");
    xc->s_ny = num_patches * num_valid_az;

    prf[0] = prm_get_f64(m_prm, "PRF");
    prf[1] = prm_get_f64(s_prm, "PRF");
    xc->astretcha = prf[0] > 0 ? (prf[1] - prf[0]) / prf[0] : 0.0;

    if (!args->noshift) {
        xc->x_offset = prm_get_int(s_prm, "rshift");
        xc->y_offset = prm_get_int(s_prm, "ashift");
    } else
        xc->x_offset = xc->y_offset = 0;

    xc->xsearch = args->xsearch ? args->xsearch : 64;
    xc->ysearch = args->ysearch ? args->ysearch : 64;

    xc->nxl = args->nx ? args->nx : 16;
    xc->nyl = args->ny ? args->ny : 32;

    if (args->norange)
        xc->ri = 1;
    else
        xc->ri = args->range_interp ? args->range_interp : 2;

    if (args->nointerp)
        xc->interp_factor = 1;
    else
        xc->interp_factor = args->interp ? args->interp : 16;

    xc->n2x = xc->n2y = 8;

    /* Nyquist handling in FFT sub-pixel interpolation.
     * Default 0 = GMTSAR-compatible (fft_arrange_interpolate, no split) so
     * results reproduce the reference xcorr; -nyquist_split enables the
     * symmetric split. */
    xc->nyquist_split = args->nyquist_split ? 1 : 0;

    /* Integrated post-processing / geocoding (auto if trans.dat present).
     * snr/psnr default to -1 (unset) -> use 10/5; an explicit 0 disables that filter. */
    xc->snr_thr = args->snr >= 0 ? args->snr : 10;
    xc->psnr_thr = args->psnr >= 0 ? args->psnr : 5;
    /* Geocoding is opt-in (-geocode) so that a stray trans.dat cannot trigger
     * side effects when xcorr_cc stands in for xcorr inside align scripts.
     * -no_geocode is kept for backward compatibility and still forces it off. */
    xc->do_geocode = (args->geocode && !args->no_geocode) ? 1 : 0;
    xc->do_blockmedian = args->no_blockmedian ? 0 : 1;

    /* GPU throttle: rest briefly every batch of patches so a single GPU that
     * also drives the display stays responsive and gets thermal/power headroom.
     * Defaults leave a small headroom (~a few % throughput cost). Disable with
     * -throttle 0 when the display runs on another GPU (e.g. the iGPU). */
    xc->throttle_ms = args->throttle_ms >= 0 ? args->throttle_ms : 2;
    xc->throttle_every = args->throttle_every > 0 ? args->throttle_every : 64;

    prm_close(&m_prm);
    prm_close(&s_prm);
}

void parse_opts(struct st_xcorr_args *xa, int argc, char **argv) {
    enum {
        OPT_NX = 10,
        OPT_NY = 20,
        OPT_RANGE_INTERP = 30,
        OPT_XSEARCH = 40,
        OPT_YSEARCH = 50,
        OPT_INTERP = 60,
        OPT_NO_SHIFT = -10,
        OPT_NOINTERP = -20,
        OPT_NORANGE = -30,
        OPT_DEVICE = -40,
        OPT_NYQUIST_SPLIT = -50,
        OPT_NO_GEOCODE = -60,
        OPT_NO_BLOCKMEDIAN = -70,
        OPT_GEOCODE = -80,
        OPT_SNR = 70,
        OPT_PSNR = 80,
        OPT_THROTTLE = 90,
        OPT_THROTTLE_EVERY = 100,
        OPT_HELP = -100,
    };

    static const char *help = \
        "xcorr_cc - CUDA 加速的二维振幅互相关 / 像素偏移追踪 (POT)\n\n"
        "用法: xcorr_cc 主影像.PRM 辅影像.PRM [选项...]\n"
        "  主影像.PRM / 辅影像.PRM   已配准的 GMTSAR SLC 参数文件 (主=参考, 辅=搜索)\n"
        "\n"
        "采样与搜索:\n"
        "  -nx  n                距离向(x)采样点数\n"
        "  -ny  n                方位向(y)采样点数        (总计算量 = nx*ny)\n"
        "  -xsearch xs           距离向搜索半径, 2的幂[32/64/128/256], 默认 64\n"
        "  -ysearch ys           方位向搜索半径, 2的幂, 默认 64\n"
        "  -noshift              忽略 PRM 的 rshift/ashift(置0); 已配准影像测残余形变时用\n"
        "插值:\n"
        "  -range_interp ri      距离向 FFT 插值倍数(2的幂), 默认 2;  -norange 关闭\n"
        "  -interp factor        相关面亚像素插值倍数, 默认 16;      -nointerp 关闭\n"
        "  -nyquist_split        亚像素插值对称拆分 Nyquist(默认关 = 与原版 GMTSAR 逐点一致)\n"
        "抗异常值 + 集成后处理 (默认关闭, 需显式开启):\n"
        "  -geocode              开启集成后处理: 过滤/网格化/地理编码 (需当前目录有 trans.dat)\n"
        "  -snr  n               地理编码的相关阈值, 默认 10   (0 = 不按相关过滤)\n"
        "  -psnr n               峰显著性阈值, 剔除杂峰/极大异常值, 默认 5  (0 = 不过滤)\n"
        "  -no_blockmedian       网格化用原始 xyz2grd(保留逐点值), 而非默认 blockmedian + 3x3 中值去毛刺\n"
        "  -no_geocode           兼容旧脚本保留; 现在默认即不做地理编码\n"
        "GPU 负载冗余 (单卡既算又显时防止桌面卡死 + 留散热/供电余量):\n"
        "  -throttle ms          每算一批点让 GPU 歇 ms 毫秒, 默认 2 (0 = 跑满速, 显示器接核显时用)\n"
        "  -throttle_every n     每 n 个采样点休息一次, 默认 64 (n 越小越跟手但越慢)\n"
        "\n"
        "输出:\n"
        "  freq_xcorr.dat   6 列: x_像素  距离偏移  y_像素  方位偏移  相关(0-100)  peak_snr(峰显著性)\n"
        "  azi_offset_ll.grd / rng_offset_ll.grd   (仅 -geocode 且当前目录有 trans.dat 时生成; 地理坐标, 单位 m)\n"
        "\n"
        "示例:\n"
        "  xcorr_cc master.PRM aligned.PRM -nx 100 -ny 200 -xsearch 64 -ysearch 64 -noshift -psnr 6\n";

    static struct option long_options[] = {
        { "noshift", no_argument, NULL, OPT_NO_SHIFT },
        { "nx", required_argument, NULL, OPT_NX },
        { "ny", required_argument, NULL, OPT_NY },
        { "nointerp", no_argument, NULL, OPT_NOINTERP },
        { "norange", no_argument, NULL, OPT_NORANGE },
        { "range_interp", required_argument, NULL, OPT_RANGE_INTERP },
        { "xsearch", required_argument, NULL, OPT_XSEARCH },
        { "ysearch", required_argument, NULL, OPT_YSEARCH },
        { "interp", required_argument, NULL, OPT_INTERP },
        { "af", required_argument, NULL, OPT_DEVICE },
        { "nyquist_split", no_argument, NULL, OPT_NYQUIST_SPLIT },
        { "snr", required_argument, NULL, OPT_SNR },
        { "psnr", required_argument, NULL, OPT_PSNR },
        { "throttle", required_argument, NULL, OPT_THROTTLE },
        { "throttle_every", required_argument, NULL, OPT_THROTTLE_EVERY },
        { "geocode", no_argument, NULL, OPT_GEOCODE },
        { "no_geocode", no_argument, NULL, OPT_NO_GEOCODE },
        { "no_blockmedian", no_argument, NULL, OPT_NO_BLOCKMEDIAN },
        { "help", no_argument, NULL, OPT_HELP },
        { 0, 0, 0, 0 },
    };

    if (argc == 1) {
        fputs(help, stdout);
        exit(0);
    }

    memset(xa, 0, sizeof(struct st_xcorr_args));
    xa->snr = -1;   /* -1 = unset (apply default); 0 = disable that filter */
    xa->psnr = -1;
    xa->throttle_ms = -1;    /* -1 = unset -> default 2ms; 0 = full speed */
    xa->throttle_every = -1; /* -1 = unset -> default 64 */

    while (1) {
        int opt, long_index, int_arg;
        opt = getopt_long_only(argc, argv, "", long_options, &long_index);

        if (opt == -1) break;

        if (opt > 0) {
            char *endptr;
            int_arg = strtol(optarg, &endptr, 10);
            if (*endptr != '\0') {
                fprintf(stderr, "Invalid argument for -%s option", long_options[long_index].name);
                exit(-1);
            }
        }

        switch (opt) {
            case OPT_NX:
                xa->nx = int_arg;
                break;
            case OPT_NY:
                xa->ny = int_arg;
                break;
            case OPT_XSEARCH:
                xa->xsearch = int_arg;
                break;
            case OPT_YSEARCH:
                xa->ysearch = int_arg;
                break;
            case OPT_INTERP:
                xa->interp = int_arg;
                break;
            case OPT_DEVICE:
                if (!strcmp(optarg, "cuda"))
                    xa->device = XCORR2_DEVICE_CUDA;
                else if (!strcmp(optarg, "opencl"))
                    xa->device = XCORR2_DEVICE_OPENCL;
                else if (!strcmp(optarg, "cpu"))
                    xa->device = XCORR2_DEVICE_CPU;
                else {
                    fputs(help, stdout);
                    exit(-1);
                }
                break;
            case OPT_RANGE_INTERP:
                xa->range_interp = int_arg;
                break;
            case OPT_NO_SHIFT:
                xa->noshift = true;
                break;
            case OPT_NOINTERP:
                xa->nointerp = true;
                break;
            case OPT_NORANGE:
                xa->norange = true;
                break;
            case OPT_NYQUIST_SPLIT:
                xa->nyquist_split = true;
                break;
            case OPT_SNR:
                xa->snr = int_arg;
                break;
            case OPT_PSNR:
                xa->psnr = int_arg;
                break;
            case OPT_THROTTLE:
                xa->throttle_ms = int_arg;
                break;
            case OPT_THROTTLE_EVERY:
                xa->throttle_every = int_arg;
                break;
            case OPT_GEOCODE:
                xa->geocode = true;
                break;
            case OPT_NO_GEOCODE:
                xa->no_geocode = true;
                break;
            case OPT_NO_BLOCKMEDIAN:
                xa->no_blockmedian = true;
                break;
            case OPT_HELP:
                fputs(help, stdout);
                exit(0);
            default:
                abort();
        }
    }

    if (optind < argc)
        xa->m_prm = argv[optind++];
    else {
        fprintf(stderr, "错误: 未指定主影像 PRM 文件。\n\n");
        fputs(help, stderr);
        exit(-1);
    }

    if (optind < argc)
        xa->s_prm = argv[optind++];
    else {
        fprintf(stderr, "错误: 未指定辅影像 PRM 文件。\n\n");
        fputs(help, stderr);
        exit(-1);
    }
}
