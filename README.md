# SimplePathTracing

一个用 C++20 和 OpenGL 4.3 Compute Shader 写的交互式路径追踪器。保留了最初的彩色房间、玻璃球、旋转盒子和两盏灯。默认以 1920×1080、最深 5 次求交渲染，静止时逐步累积，移动时重新采样。

## Windows 快速开始

在项目根目录打开 PowerShell，运行以下两行。

```powershell
.\build.cmd
.\build\bin\Release\SimplePathTracing.exe
```

已经构建过时，可以直接双击 `build\bin\Release\SimplePathTracing.exe`。移动程序时请带上同目录的 `shaders` 文件夹。窗口会按比例缩放显示，渲染分辨率由命令行控制。

- 构建需要 VS 2022 的 C++ 桌面工具、Windows SDK、CMake 3.24+ 和 Python 3.7+。脚本通过 vswhere 定位 VS 和随附的 CMake。Python 只用标准库。
- 首次构建会下载并校验 GLFW 3.4、GLM 1.0.1、GLAD 0.1.36 和 stb_image_write。源码在 `build/_deps`，GLAD 从包内规范生成到 `build/loader`。不需要改系统 PATH，也不需要安装 CUDA、OptiX 或 Assimp。
- 用 VS 打开 [SimplePathTracing.sln](SimplePathTracing.sln)，选择 x64 Debug，按 F5 调试。也可执行 `.\build.cmd Debug`。两种方式都使用 [CMakeLists.txt](CMakeLists.txt)。
- 修改 GLSL 后重新构建，脚本会复制着色器。编译错误会打印到控制台。原仓库里的预编译库和备用模型加载代码不参与构建。

## 交互

| 按键 | 功能 |
| --- | --- |
| W / A / S / D，Q / E | 前后左右移动，下降或上升 |
| 方向键，R | 转动视角，恢复初始相机 |
| N | 切换降噪，保留原始累积 |
| L | 切换光源直接采样和多重重要性采样，重新累积 |
| + / - | 每次调整 0.25 EV 曝光 |
| 空格 | 暂停或继续。每累积 2048 spp 自动暂停 |
| P | 在当前工作目录保存全分辨率的 `capture-时间戳.png` |
| Esc | 退出 |

## 离线渲染与测试

`--samples` 指定每个像素的采样数（spp）。批处理使用隐藏的 GLFW 窗口，仍需要支持 OpenGL 4.3 的图形环境。省略 `--output` 时只做测速和 HDR 数值检查。

```powershell
$exe = ".\build\bin\Release\SimplePathTracing.exe"
& $exe --samples 32
& $exe --width 3840 --height 2160 --depth 5 --samples 512 --output build/4k.png

# 用同一场景和采样数分离光源采样和降噪的影响
& $exe --samples 16 --no-direct --no-denoise --output build/bsdf.png
& $exe --samples 16 --no-denoise --output build/mis.png
& $exe --samples 16 --output build/denoised.png
& $exe --samples 4096 --no-denoise --output build/ref.png

# 也可以通过 CTest 运行
python .\tests\render.py $exe
```

测试覆盖非整工作组大小的 321×181 图像、PNG 尺寸、固定种子的可重复性、两种采样方式的平均亮度、降噪与累积隔离，以及错误参数。批处理会检查线性 RGB 是否含负值、NaN 或无穷大。

## 本机实测

[逐项消融实验与原始数据](bench/README.md) 单独复测了工作组、派发、随机数、求交、场景特化、光源采样和降噪。在原版四分块下，仅把工作组从 1×1 改为 8×8 就快了约 13 倍。运行 `.\build.cmd Release ablation` 可复测。下面保留首次三轮计时，消融实验另用 GPU 计时器和九轮随机顺序复核。

RTX 5090，驱动 616.92，Windows x64 Release，1920×1080，深度 5。预热 4 spp 后用 `glFinish` 同步，在 32 spp 的区间内计时，取三次测量的中位数。

| 版本 | 每增加 1 spp 的追踪耗时 | 32 spp 追踪总耗时 |
| --- | ---: | ---: |
| 原版 cb8396b | 12.16 ms | 389.3 ms |
| 新版，开启直接采样与 MIS | 0.181 ms | 5.80 ms |

原版基准保留原始计算着色器和四分块调度，补上缺少的构建依赖、内存屏障和计时逻辑，去掉每块的窗口绘制与交换。新版的 `trace_ms` 包含完整采样调度和同步，`post_ms` 单列最后一次降噪与色调映射。两者都排除启动、窗口刷新、读回和 PNG 编码。这个约 67 倍的结果只描述该场景的采样吞吐，不能直接换算成游戏帧率。随机数、旋转中心、截断路径和输出色彩都已修正，新旧版画面会有差异。

同一新版场景下，以 4096 spp 未降噪 PNG 为参考，对 16 spp 图像的 8 位 RGB 通道计算均方根误差。只采样材质方向为 42.11，加入直接采样与 MIS 后为 15.83，进一步开启降噪后为 2.71。这个指标衡量显示结果，空间滤波可能抹平细小反射，高采样输出可用 `--no-denoise` 保留细节。

## 代码导览

- [pathtracing.comp](shaders/pathtracing.comp) 使用 8×8 工作组、整帧派发和越界检查。像素位置与采样序号决定 PCG 随机序列，不需要逐像素随机状态缓冲。第一次采样直接覆盖旧值，以后在线性 HDR 空间做增量平均。
- 场景几何与材质集中在同一着色器的 `intersectScene`、`reflectance` 和 `emission`。盒子采用局部坐标系下的 slab 求交。阴影射线利用房间的凸性省去墙面测试。改变房间形状或加入遮挡墙时，应同步更新该逻辑。面向这个小型固定场景，当前实现没有构建 BVH，也没有调用 RT Core。
- 漫反射使用余弦加权半球采样，顶灯按面积采样，球灯按可见立体角采样。MIS 用两种采样密度的平方权重合并贡献。玻璃支持菲涅耳反射和全反射，金属用窄锥近似粗糙反射。环境为黑色，达到深度上限时只保留已收集的辐射亮度。
- [denoise.comp](shaders/denoise.comp) 用首个可见表面的法线、深度和颜色引导三轮 à-trous 滤波。[renderer.h](include/renderer.h) 将中间纹理与原始累积隔离，[pathtracing.frag](shaders/pathtracing.frag) 负责曝光、色调映射和 sRGB 编码。

## 原作记录

[2024 年的渲染截图](https://github.com/user-attachments/assets/2b9178bc-cbfa-401a-9fdf-f10a52d6970e) · [EzRT](https://github.com/AKGWSB/EzRT) · [sjtu-se-cg](https://github.com/scarletfantasy/sjtu-se-cg)

## 许可与第三方材料

本仓库原创内容的许可条款见 [MITNC-1.0](LICENSE)。第三方材料保留各自的许可和版权声明，详见 [THIRD_PARTY.md](THIRD_PARTY.md)。构建时下载的依赖及其版本列在 [CMakeLists.txt](CMakeLists.txt) 中。
