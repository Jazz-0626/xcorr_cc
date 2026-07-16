# xcorr_cc - CUDA-Accelerated Pixel Offset Tracking for GMTSAR

xcorr_cc 是基于原生 CUDA 的 GMTSAR `xcorr` 模块加速实现，用于计算 SAR 影像对之间的二维互相关偏移场（Pixel Offset Tracking, POT）。配合仓库内的 `pot_geocode.csh` / `pot_merge.csh` 即可从 SLC 影像对得到地理编码后的方位向/距离向偏移场。

> **致谢 / Attribution.** 本项目是在 CUI Hao (cuihao.leo) 的 MIT 项目 **"Parallel xcorr programs for GMTSAR"**（提供 `xcorr2` 多线程版与 `xcorr2_cl` OpenCL 版）基础上的 **CUDA/cuFFT 重写衍生版**：参数解析与 PRM 读取等辅助代码（`xcorr2_args.c/.h`、`prm_helper.c`）直接沿用其实现，核心算法源自 Scripps **GMTSAR** 的 `xcorr` 模块（D. Sandwell 等）。`xcorr_cc.cu` 的 CUDA 核函数实现与 `pot_*.csh` 脚本为本仓库新增。沿用上游 MIT 许可（见 `LICENSE`，版权归原作者）。

## 更新记录

### 2026-07-16 — 可安全替换 GMTSAR align 步骤的 xcorr（行为收敛 + 预检修复）

- **集成地理编码改为显式开启**：新增 `-geocode` 选项；默认只输出 `freq_xcorr.dat`，不再因当前
  目录恰好存在 `trans.dat` 而自动网格化/地理编码（此前在 align 等场景是意外副作用）。指定
  `-geocode` 但缺 `trans.dat` 时给出显式警告。旧的 `-no_geocode` 保留兼容（等价于默认行为）。
- **内存预检改用 MemAvailable**：预检由 `_SC_AVPHYS_PAGES`（≈MemFree）改为优先读
  `/proc/meminfo` 的 `MemAvailable`（计入可回收 page cache），修复 cache 占满时误报
  "pinned host memory 不足"拒跑的问题；读不到 /proc 时回退 sysconf，预算仍取可用量的 60%。
- **align 替换验证（S1 IW2 真实数据，25024×12188 SLC 对，与原版 xcorr 双轨逐层对比）**：
  同参数（128/128 与 64/64 两组）偏移量 ~99% 逐位相等（分歧点均为低相关杂点或 TOPS burst
  边界歧义峰）；`fitoffset.csh` 六参数差 ≤6e-6 像素；`resamp` 后 SLC 最大差 3 DN（差值 RMS
  为信号的 0.064%）；下游干涉图相位差 RMS 0.0005 rad（≈0.002 mm LOS）。耗时 317/368 s（CPU）
  vs 3.2/3.1 s（RTX 2070 SUPER），**加速 101–118 倍**。可在 `p2p_processing.csh`/`align.csh`
  等处直接同参替换 `xcorr`。本次改动重编译后回归：同参输出与改动前逐字节一致。

## 依赖与部署

| 依赖 | 用途 | 本仓库验证环境 |
|------|------|----------------|
| CUDA Toolkit (>=11.0) | nvcc / cuFFT / cudart | CUDA 12.2 |
| glib-2.0 (+ pkg-config) | 参数与数据结构 | glib 2.72.4 |
| NVIDIA GPU + 驱动 | 运行 | RTX 4090 (sm_89), driver 595.71 |
| GMTSAR（`proj_ra2ll.csh` 等，需在 PATH） | `pot_geocode.csh` 地理编码 | GMTSAR + GMT 6.3.0 |

> CUDA 自带的 `cub` 头文件已随 Toolkit 提供，无需单独安装。GMTSAR 仅 `pot_*.csh` 后处理脚本需要；`xcorr_cc` 本体不依赖 GMTSAR。

## 编译

```bash
cd xcorr_cc
make                   # 自动检测 GPU 架构（detect_arch.cu → nvidia-smi compute_cap，回退 sm_70）
make CUDA_ARCH=sm_89   # 手动指定（如 RTX 4090 用 sm_89、H100 用 sm_90）
make print-config      # 打印探测到的 nvcc / 架构 / 路径
make clean             # 清理 *.o 与可执行文件
```

### GPU 架构兼容性
- **架构自动检测**：`detect_arch.cu` 读取本机 compute capability（失败则退回 `nvidia-smi`，再退回 `sm_70`）；也可 `make CUDA_ARCH=sm_XX` 显式指定。
- **已验证可编译架构**：`sm_50 / 52 / 60 / 70 / 75 / 80 / 86`（CUDA 11.5 实测）。`sm_50/52`（Maxwell）无硬件双精度 `atomicAdd`，源码内置软件回退（`__CUDA_ARCH__ < 600`），对新架构零开销。
- **架构 ↔ CUDA 版本**：`sm_89`(Ada/RTX 4090) 需 **CUDA ≥ 11.8**，`sm_90`(Hopper) 需 **CUDA ≥ 12.0**——这是工具链要求，源码本身架构无关。

### 老工具链 / 系统版 CUDA
- **系统版 CUDA**（nvcc 在 `/usr/bin`、无 `/usr/local/cuda`，如 Ubuntu `nvidia-cuda-toolkit`）：用 `./build_local.sh`（自动指向 `/usr` 头/库并自动探测架构）。
- **CUDA ≤ 11.5 + gcc ≥ 11** 报 `std_function.h: parameter packs not expanded` 时：先跑 `scripts/make_gcc11_compat.sh` 从本机 libstdc++ 生成补丁头（写到 git-ignored 的 `cuda11_gcc11_fix/`，Makefile 会自动 `-I` 进去），再 `make`。**CUDA ≥ 11.6 无需此步**。

> 标准 `/usr/local/cuda` + CUDA ≥ 11.6 环境直接 `make clean && make` 即可，无需上述任何附加步骤。

## 基本用法

```bash
xcorr_cc master.PRM aligned.PRM [options]
```

输出文件 `freq_xcorr.dat`，每行格式（**第 6 列 `peak_snr` 为新增**）：
```
 x_pixel  x_offset  y_pixel  y_offset  correlation  peak_snr
```

- `x_pixel`, `y_pixel`: 采样点在主影像中的像素坐标（距离向, 方位向）
- `x_offset`: 距离向偏移量（像素），正值表示辅影像相对主影像在距离向正方向偏移
- `y_offset`: 方位向偏移量（像素），正值同理
- `correlation`: 归一化互相关系数（0-100），越高表示匹配越可靠
- `peak_snr`: **相关面峰显著性** = (峰值 − 面均值)/面标准差。尖锐唯一峰得分高；混在众多旁瓣里的杂峰得分低。**用于剔除极大异常值（gross outlier）**——很多杂峰的 `correlation` 中等能过阈值，但 `peak_snr` 很低。经验：正常点中位 ~9，杂峰点中位 ~5；`peak_snr > 5~6` 可去除约 90–97% 的杂峰，仅损失少量好点。

### 异常值抑制 + 一键地理编码（集成后处理，`-geocode` 显式开启）

加 `-geocode` 且当前目录存在 `trans.dat` 时，`xcorr_cc` 算完 `freq_xcorr.dat` 后会接着：按 `correlation`、`peak_snr`、搜索边界过滤 → 转米 → `blockmedian`/`xyz2grd` 网格化 → `proj_ra2ll.csh` 地理编码，直接产出 `azi_offset_ll.grd` / `rng_offset_ll.grd`，无需再手动跑 `pot_geocode.csh`（需 GMT + GMTSAR 在 PATH）。**默认不做地理编码**（2026-07 起改为 opt-in，避免在 align 等场景因目录里恰有 `trans.dat` 而触发副作用），旧的 `-no_geocode` 保留兼容。

| 选项 | 说明 |
|------|------|
| `-geocode` | **开启**集成后处理/地理编码（需 `trans.dat`；默认关闭） |
| `-snr n` | 地理编码过滤的相关阈值（默认 10；`0` = 不按相关过滤） |
| `-psnr n` | 峰显著性阈值，剔除杂峰（默认 5；`0` = 不按 peak_snr 过滤） |
| `-no_geocode` | 兼容旧脚本保留；现在默认即不做地理编码 |
| `-no_blockmedian` | 网格化用**原始 `xyz2grd`**（保留全部点、不去毛刺），而非默认的 `blockmedian` + 3×3 中值去毛刺 |

> **blockmedian 去毛刺（默认开，`-no_blockmedian` 关）**：`blockmedian` 网格化后接 `gmt grdfilter -Fm3 -Dp -Nr` 3×3 中值滤波，**保覆盖去尖峰**——实测方位向残余尖峰(|z|>50m) 22→5、场 std 25.7→4.2m，椒盐噪声消除、相干斑块显露；`-Nr` 保持有效点数不变。要保留原始逐点值自行处理则加 `-no_blockmedian`。
>
> 独立脚本 `pot_geocode.csh` 也新增第 9 个可选参数 `psnr`（默认 5），并对旧的 5 列文件自动跳过该过滤。

---

## 完整参数说明

### 输入参数

| 参数 | 说明 |
|------|------|
| `master.PRM` | 主（参考）影像的 GMTSAR 参数文件 |
| `aligned.PRM` | 辅（搜索）影像的 GMTSAR 参数文件 |

### 采样控制

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `-nx N` | 16 | 距离向(x)采样点数 |
| `-ny N` | 32 | 方位向(y)采样点数 |

nx 和 ny 决定在影像上均匀布置多少个采样点。采样间距由以下公式决定：

```
xinc = (num_rng_bins - 2*(xsearch + 2*xsearch)) / (nx + 3)
yinc = (num_lines    - 2*(ysearch + 2*ysearch)) / (ny + 1)
```

其中 `num_rng_bins` 和 `num_lines` 从 PRM 文件读取。通常应根据期望的 xinc/yinc 反算 nx/ny（见下方推荐参数）。

**总计算量 = nx * ny**，直接决定运行时间。

### 搜索窗口

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `-xsearch X` | 64 | 距离向搜索半径（像素，必须是2的幂：32, 64, 128, 256） |
| `-ysearch Y` | 64 | 方位向搜索半径（像素，必须是2的幂） |

这是最关键的参数，控制三个方面：

1. **最大可测偏移量**：距离向 = ±xsearch/ri 像素，方位向 = ±ysearch 像素
2. **相关窗口大小**：nx_corr = 2*xsearch, ny_corr = 2*ysearch（像素）
3. **Patch 尺寸**：npx = 4*xsearch, npy = 4*ysearch（像素）

**物理含义**：相关窗口越大，匹配越稳定（高信噪比），但空间分辨率越低，无法分辨窗口尺寸以下的变形细节。选择时需权衡：
- 窗口太小 → 噪声大，低相干区域相关失败
- 窗口太大 → 空间分辨率差，模糊小尺度变形

### 插值控制

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `-range_interp ri` | 2 | 距离向插值倍数（2的幂）。对复数SLC做FFT插值，提高距离向分辨率 |
| `-interp factor` | 16 | 亚像素插值倍数。对相关面做FFT插值实现亚像素精度 |
| `-norange` | — | 禁用距离向插值（等效 ri=1） |
| `-nointerp` | — | 禁用亚像素插值（等效 factor=1） |

**ri (range_interp)** 的作用：对 SLC 数据在距离向做 FFT 零填充插值，将有效距离向像素尺寸从 `rng_pixel` 缩小为 `rng_pixel/ri`。这使得距离向偏移量精度提升。

**interp factor** 的作用：在找到整数像素峰值后，对峰值附近 8x8 区域的相关面做 FFT 零填充插值（放大 factor 倍），实现亚像素定位。最终精度约 1/(ri * factor) 像素。

默认 ri=2, factor=16 → 亚像素精度约 1/32 像素（距离向）和 1/16 像素（方位向）。

### 偏移控制

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `-noshift` | — | 忽略 PRM 中的 rshift/ashift，将初始偏移设为 0 |

当 SLC 已经过配准（`p2p_processing.csh` 的 align 步骤），辅影像已重采样对齐，此时 `-noshift` 是正确选择——xcorr 测量的是残余偏移（即地表形变引起的偏移）。

不使用 `-noshift` 时，程序从辅影像 PRM 读取 `rshift` 和 `ashift` 作为搜索的初始偏移中心。

---

## 输出解读

### freq_xcorr.dat 格式

```
 x_pixel  x_offset  y_pixel  y_offset  correlation  peak_snr
 4164     0.156     882      0.000     73.65        14.20
```

- **x_offset**：正值 = 辅影像在距离向远离卫星方向偏移。对于升轨右视SAR，正值对应 LOS 远离方向（可能是地面远离卫星运动或地表沉降）
- **y_offset**：正值 = 辅影像在方位向（卫星飞行方向）偏移
- **correlation**：0-100 的归一化互相关系数。经验阈值：
  - \> 50: 高质量匹配
  - 30-50: 可用但需谨慎
  - < 30: 不可靠，建议过滤
  - 接近 0: 完全失相干（水体、植被、雪面等）

### 偏移量转换为物理位移

```
距离向位移(m) = x_offset * rng_pixel_size
方位向位移(m) = y_offset * azi_pixel_size
```

其中：
```
rng_pixel_size = 299792458 / (2 * rng_samp_rate)    (米/像素)
azi_pixel_size = ground_velocity / PRF               (米/像素)
ground_velocity = SC_vel / sqrt(1 + SC_height / earth_radius)
```

---

## 派生参数速查

| 符号 | 公式 | 含义 |
|------|------|------|
| nx_corr | 2 * xsearch | 相关窗口距离向尺寸(像素) |
| ny_corr | 2 * ysearch | 相关窗口方位向尺寸(像素) |
| npx | 4 * xsearch | Patch 距离向尺寸(像素) |
| npy | 4 * ysearch | Patch 方位向尺寸(像素) |
| xinc | (m_nx - 6*xsearch) / (nx+3) | 距离向采样间距(像素) |
| yinc | (m_ny - 6*ysearch) / (ny+1) | 方位向采样间距(像素) |
| 最大距离偏移 | ±xsearch / ri | 可测距离向偏移范围(像素) |
| 最大方位偏移 | ±ysearch | 可测方位向偏移范围(像素) |
| 窗口地面尺寸 | nx_corr * rng_pixel × ny_corr * azi_pixel | 相关窗口的物理大小(m×m) |
| 亚像素精度 | 1 / (ri * interp_factor) | 距离向亚像素精度(像素) |

---

## 卫星参数推荐

### 三种卫星 SLC 像素特征

| | Sentinel-1 IW | LT1 (陆探一号) Strip | ALOS-2 Wide-Swath |
|---|---|---|---|
| 波段 | C (5.55 cm) | L (23.8 cm) | L (24.2 cm) |
| 距离向像素 | **2.33 m** | **1.67 m** | **8.59 m** |
| 方位向像素 | **14.72 m** | **1.57 m** | **2.17 m** |
| 长宽比 (rng:azi) | 1 : 6.3 | 1 : 1.1 | 4.0 : 1 |
| 典型影像尺寸 | 25000 × 13500 | 17000 × 38000 | 4600 × 174000 |
| 特点 | 方位向很粗，距离向较细 | 近正方像素，分辨率均衡 | 距离向很粗，方位向较细 |

### 参数选择原则

1. **xsearch/ysearch** 由预期最大形变量决定：max_offset(像素) = max_displacement(m) / pixel_size(m)。需保证 xsearch/ri > max_offset_range, ysearch > max_offset_azimuth
2. **xinc/yinc** 的 Nyquist 下限是 corr_window_size / 2 像素，但通常取远小于此的值以获得连续的偏移场
3. **计算量 = nx * ny**，与运行时间成正比

---

### Sentinel-1 IW 推荐参数

特点：方位向像素粗(14.7m)，距离向细(2.3m)。方位向信息最稀疏，需要在方位向尽量密采样。

| 方案 | xsearch | ysearch | xinc | yinc | nx | ny | 总点数 | 窗口(m) | 最大偏移(m) | 特点 |
|------|---------|---------|------|------|-----|-----|--------|---------|-------------|------|
| **S1-A: 快速概览** | 64 | 64 | 16 | 2 | 1585 | 6575 | 10.4M | 298×1884 | ±74/±943 | 约3h，适合快速查看 |
| **S1-B: 标准** | 64 | 64 | 8 | 1 | 3173 | 13151 | 41.7M | 298×1884 | ±74/±943 | 约12h，常规生产 |
| **S1-C: 高分辨率** | 32 | 32 | 4 | 1 | 6313 | 13343 | 84.2M | 149×942 | ±37/±471 | 约12h，小变形用 |

```
# Sentinel-1 示例命令（方案 S1-B）
# 影像: 25792 × 13536, rng=2.33m, azi=14.72m
xcorr_cc master.PRM aligned.PRM -nx 3173 -ny 13151 -xsearch 64 -ysearch 64 -noshift
```

> 注：Sentinel-1 的方位向像素(14.7m)远大于距离向(2.3m)。相关窗口在方位向的物理范围很大(~1.9km)，方位向偏移场的空间分辨率受限于此。如果关注小尺度变形，建议降低 ysearch 至 32。


### LT1 (陆探一号) Strip 推荐参数

特点：近正方像素(1.67m×1.57m)，L波段穿透能力强。分辨率均衡，最适合高分辨率偏移追踪。

| 方案 | xsearch | ysearch | xinc | yinc | nx | ny | 总点数 | 窗口(m) | 最大偏移(m) | 特点 |
|------|---------|---------|------|------|-----|-----|--------|---------|-------------|------|
| **LT-A: 快速概览** | 64 | 64 | 16 | 4 | 1031 | 9383 | 9.7M | 213×200 | ±53/±200 | 约3h，适合快速查看 |
| **LT-B: 标准** | 64 | 64 | 4 | 1 | 4137 | 37539 | 155M | 213×200 | ±53/±200 | 约43h(单)/约55h(双)，标准密度 |
| **LT-C: 大形变** | 128 | 128 | 4 | 1 | 4137 | 37539 | 155M | 427×401 | ±107/±401 | 约62h(单)/约80h(双)，适合同震 |
| **LT-D: 快速大形变** | 128 | 128 | 8 | 2 | 2067 | 18769 | 38.8M | 427×401 | ±107/±401 | 约15h(单)，同震快速 |

```
# LT1 示例命令（方案 LT-C: 大形变，推荐同震研究）
# 影像: 17328 × 38308, rng=1.67m, azi=1.57m
xcorr_cc master.PRM aligned.PRM -nx 4137 -ny 37539 -xsearch 128 -ysearch 128 -noshift
```

> LT-B 和 LT-C 的 nx/ny 相同但 xsearch 不同：LT-B 的搜索范围±53m，适合震间缓慢形变；LT-C 的搜索范围±107m/±401m，适合同震大形变(如 M6+ 地震)。


### ALOS-2 Wide-Swath 推荐参数

特点：距离向像素粗(8.6m)，方位向细(2.2m)。距离向信息最稀疏，与 Sentinel-1 相反。

| 方案 | xsearch | ysearch | xinc | yinc | nx | ny | 总点数 | 窗口(m) | 最大偏移(m) | 特点 |
|------|---------|---------|------|------|-----|-----|--------|---------|-------------|------|
| **AL-A: 快速概览** | 64 | 64 | 2 | 16 | 2107 | 10882 | 22.9M | 1099×278 | ±275/±139 | 约6h，快速查看 |
| **AL-B: 标准** | 64 | 64 | 1 | 4 | 4217 | 43527 | 183.5M | 1099×278 | ±275/±139 | 约51h，常规生产 |
| **AL-C: 大形变** | 128 | 128 | 1 | 4 | 3833 | 43407 | 166.4M | 2199×556 | ±549/±278 | 约66h，同震研究 |

```
# ALOS-2 Wide-Swath 示例命令（方案 AL-B）
# 影像: 4598 × 174176, rng=8.59m, azi=2.17m
xcorr_cc master.PRM aligned.PRM -nx 4217 -ny 43527 -xsearch 64 -ysearch 64 -noshift
```

> 注：ALOS-2 Wide-Swath 距离向像素粗(8.6m)，对距离向偏移检测能力有限。如有 ALOS-2 StripMap (Fine) 数据（距离向~1.9m, 方位向~2.5m），参数选择类似 LT1。

---

## 计算 nx/ny 的公式

给定目标 xinc 和 yinc：

```
nx = floor((num_rng_bins - 6 * xsearch) / xinc) - 3
ny = floor((num_lines   - 6 * ysearch) / yinc) - 1
```

验证：
```
actual_xinc = (num_rng_bins - 6 * xsearch) / (nx + 3)    # 应等于目标 xinc
actual_yinc = (num_lines   - 6 * ysearch) / (ny + 1)     # 应等于目标 yinc
```

---

## 与原版 xcorr 的差异

xcorr_cc 基于 xcorr3 CUDA 实现，修复了以下问题：

1. **Bug #1 (slave 距离向坐标)**: 原 xcorr3 错误地将方位向拉伸参数 (astretcha) 应用于距离向。xcorr_cc 修复为仅对方位向应用，与原版 GMTSAR xcorr 一致。

2. **Bug #2 (FFT 零填充 Nyquist) — 现为可选，默认关闭**: 亚像素插值的 2D FFT 零填充可对 X/Y 方向 Nyquist 频率做对称能量分裂（0.5/0.5），消除插值伪影。**默认关闭**，与原版 GMTSAR `fft_arrange_interpolate`（不分裂 Nyquist）逐点一致，便于复现参考实现；加 `-nyquist_split` 开启分裂。与原版逐点对比（真实 S1，2021293_2022300）实测：默认模式在 corr>60 时与原版 GMTSAR **100% 逐点相等**、corr>50 时 99.7%；开启分裂后仅在可用点造成 ≤1 个亚像素步(1/interp)差异，对方位向噪声散布无显著影响，其大偏差只出现在 corr<30 的失相干点（会被 SNR 过滤）。

3. **Bug #3 (亚像素峰值检测)**: 原 xcorr3 使用复数模值寻峰，xcorr_cc 改为使用实部，与原版 GMTSAR 行为一致。

4. **GPU 架构兼容性**: 移除硬编码的 sm_89，改为自动检测 GPU 架构。

### 性能对比

| 版本 | 200点 (S1, xsearch=64) | 155M点 (LT1, xsearch=128) |
|------|------------------------|---------------------------|
| 原版 xcorr (CPU) | 75 秒 | 估计 >500 小时 |
| xcorr_cc (RTX 4090) | 1 秒 | 约 40-60 小时 |
| 加速比 | ~75x | ~500x+ |

---

## 后处理建议

### 质量过滤

在使用 `freq_xcorr.dat` 生成偏移场之前，建议过滤：

1. **相关系数阈值**: `correlation > 30`（至少）
2. **搜索边界过滤**: 排除偏移量达到搜索窗口边界的点：
   - `|x_offset| < xsearch/ri - 2`
   - `|y_offset| < ysearch - 2`
3. **中值去噪**: 使用 `gmt blockmedian` 进行空间中值滤波

### 一键脚本（推荐）

仓库内含两个 csh 脚本封装上述全过程（依赖 GMTSAR 在 PATH）：

```bash
# freq_xcorr.dat → SNR过滤 + 搜索边界过滤 → blockmedian网格化 → 像素转米 → 地理编码
#   nx/ny 必须与 xcorr_cc 的 -nx/-ny 一致
pot_geocode.csh nx ny master.PRM trans.dat [snr=10] [xsearch=64] [ysearch=64] [ri=2]
#   产出: azi_offset_ll.grd / rng_offset_ll.grd（地理坐标）

# 拼接南北两帧地理编码偏移场（重叠区估偏置→校正→blockmedian 融合）
pot_merge.csh north_dir south_dir output_dir
#   对 azi_offset / rng_offset / snr 各分量产出 *_merged.grd
```

### 地理编码流程（手动等价）

```bash
# 1. 过滤并提取
awk '$5 > 30 && sqrt($2*$2) < 62 && sqrt($4*$4) < 126' freq_xcorr.dat > filtered.dat

# 2. 分离方位向和距离向
awk '{print $1, $3, $4}' filtered.dat > azi.dat
awk '{print $1, $3, $2}' filtered.dat > rng.dat

# 3. 中值滤波 + 成网格
gmt blockmedian azi.dat -R... -I... -Wi > azi_b.dat
gmt xyz2grd azi_b.dat -R... -I... -Gaoff.grd

# 4. 像素偏移 → 物理位移 (米)
gmt grdmath aoff.grd $azi_pixel_size MUL = azi_offset.grd
gmt grdmath roff.grd $rng_pixel_size MUL = rng_offset.grd

# 5. 雷达坐标 → 地理坐标
proj_ra2ll.csh trans.dat azi_offset.grd azi_offset_ll.grd
proj_ra2ll.csh trans.dat rng_offset.grd rng_offset_ll.grd
```

---

## 运行时间估算

运行时间 ≈ (nx * ny) / GPU_throughput

单实例 GPU 吞吐量（RTX 4090 参考值）：

| xsearch | 约吞吐量 (点/秒) |
|---------|------------------|
| 32 | ~6000 |
| 64 | ~2500 |
| 128 | ~1200 |

双实例并行时每个实例约为单实例的 60-70%。

