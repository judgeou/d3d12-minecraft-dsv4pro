# 为什么加 MSAA 不是几句话能完成

D3D12 的 MSAA 不是“打开一个开关”，它会影响**渲染管线状态、渲染目标、资源屏障、合成路径、UI/HUD 深度关系、硬件能力**等多个层面。结合这个项目，具体原因如下。

---

## 1. D3D12 里 MSAA 和 PSO 是绑定的

D3D11 时代，光栅化状态（包括多重采样）和着色器是分开绑定的；但 D3D12 把所有渲染状态打包成了 **PSO（Pipeline State Object）**。

`D3D12_GRAPHICS_PIPELINE_STATE_DESC` 里有一个：

```cpp
DXGI_SAMPLE_DESC SampleDesc;
```

它必须和**实际绑定的渲染目标采样数一致**。

也就是说，不能只把 RT 改成 4x MSAA，然后继续用原来的 1x PSO。D3D12 会校验：

> 绑定的 RTV/DSV 的 SampleDesc.Count 必须等于 PSO 的 SampleDesc.Count

否则就是运行时错误。

所以这个项目里，所有会画到场景目标的 PSO 都要额外准备 MSAA 版本：

- 世界方块（opaque / cutout）
- 水体/玻璃（translucent）
- 天空
- 动态方块（instanced）
- 传送门开口（普通/纹理）
- 手雷轨迹、爆炸粒子

这就是为什么 `MakePso` 要增加 `sampleCount` 参数，并且一次性为 2x/4x/8x 创建了多套 PSO。

---

## 2. 交换链后缓冲不能直接开 MSAA

现代 DXGI 的 **Flip Model 交换链**（`DXGI_SWAP_EFFECT_FLIP_DISCARD`）不支持多重采样后缓冲。

因此 MSAA 必须走：

```
场景先渲染到离屏 MSAA 渲染目标
        ↓
ResolveSubresource 解析到非 MSAA 纹理
        ↓
把非 MSAA 纹理 Blit 到交换链后缓冲
```

这个项目原本已经有离屏 `sceneTarget`（用于渲染分辨率缩放），但它是 1x 且同时兼作 RTV 和 SRV。加 MSAA 后，这套资源要拆成：

| 资源 | 采样数 | 用途 |
|---|---|---|
| `sceneMsaa` | 2/4/8x | 实际渲染场景 |
| `sceneTarget` | 1x | Resolve 目标 + 采样/Blit 源 |
| `sceneDepth` | 同场景色目标 | MSAA 深度 |

深度缓冲必须和颜色目标采样数一致，否则无法同时绑定。

---

## 3. D3D12 显式资源屏障

D3D12 不会自动管理资源状态，需要手动写 `ResourceBarrier`。

MSAA 场景每一帧的状态流转是：

```
sceneMsaa:   RESOLVE_SOURCE → RENDER_TARGET → RESOLVE_SOURCE
sceneTarget: PIXEL_SHADER_RESOURCE → RESOLVE_DEST → PIXEL_SHADER_RESOURCE
```

任何一个状态写错，比如在资源还是 `RENDER_TARGET` 时把它当 `RESOLVE_SOURCE` 用，或者 Resolve 目标状态不是 `RESOLVE_DEST`，都会导致：

- Debug 层报错
- 画面黑屏/闪烁
- 资源损坏

所以 `BlitScene()` 里不是简单加一行 `ResolveSubresource`，而是要同时管理三个资源的状态转换。

---

## 4. MSAA 开启后，渲染路径必须改变

项目原来的逻辑是：

```cpp
bool native = (sceneWidth == windowWidth && sceneHeight == windowHeight);
if (native) {
    // 直接渲染到后缓冲，不经过离屏
} else {
    // 渲染到 sceneTarget
    // BlitScene();
}
```

开启 MSAA 后，即使渲染分辨率和窗口一样大，也**必须**走离屏路径，因为后缓冲不能 MSAA。

所以这个 `native` 判断变成了：

```cpp
bool native = (尺寸相同) && !g_gpu.SceneMsaaEnabled();
```

这又牵出另一个问题：**HUD 和手持模型的深度关系**。

原本直接渲染到后缓冲时，场景深度还在，手持模型可以直接被世界遮挡。走离屏 MSAA + Blit 后，后缓冲里的深度是旧的/无意义的，所以 `DrawHeldItem` 必须先清空后缓冲深度，否则手持模型会和世界深度冲突。

---

## 5. 同一个绘制函数要能同时服务 MSAA 和非 MSAA 路径

这个项目还有传送门递归渲染：传送门里的画面会先渲染到**非 MSAA** 的传送门纹理。

所以同一个 `DrawWorldContents` 要画两种目标：

- 主场景：可能是 MSAA
- 传送门视图：永远是 1x

这意味着不能简单把 `psoCutout` 换成 `psoCutoutMsaa`，而是要在运行时选择：

```cpp
msaa ? SelectScenePso(psoCutout.Get(), psoCutoutMsaa)
     : psoCutout.Get();
```

多个绘制函数（世界、天空、动态方块、传送门开口、粒子）都要这样处理。

---

## 6. 硬件支持不是统一的

不是所有硬件都支持 8x MSAA 的 `R8G8B8A8_UNORM + D32_FLOAT`。

所以 `SetMsaa()` 里要用 `CheckFeatureSupport` 查询：

```cpp
D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS
```

如果用户选了 8x 但硬件不支持，就要回退到 4x 或 2x，并且把回退后的值同步回 UI。

这意味着设置项不是简单的 `int msaa`，而是：

- UI 选择
- 硬件支持查询
- 实际生效值回写
- GPU 资源重建

---

## 7. 运行时改 MSAA 要安全重建资源

切换 MSAA 不是“改个数字”。需要：

1. `WaitForGpuIdle()` 等 GPU 用完旧资源
2. `Reset()` 旧的 `sceneMsaa` / `sceneTarget` / `sceneDepth`
3. 按新采样数重新创建资源和 RTV/DSV/SRV
4. 不能影响正在使用的后缓冲和 UI

并且这个操作必须发生在 `BeginFrame()` 之前，避免命令列表已经打开后资源被替换。

---

## 8. 验证成本

最后还有验证：

- 默认 1x 路径不能有任何回归（`--selftest`、`--screenshot`）
- 强制 4x 运行不能黑屏/报错
- F1 面板要正确显示和修改
- VS Debug 工程也要编译通过

---

## 总结

加 MSAA 之所以不是几句话能完成，是因为它触动了 D3D12 的核心约束：

> **PSO 采样数 = RT 采样数 = DSV 采样数**  
> **Flip 模型后缓冲不能 MSAA**  
> **必须手动 Resolve + Barrier**  
> **主场景和传送门路径要区分**  
> **硬件能力要查询**  
> **运行时切换要安全重建资源**

这些任何一个漏掉，结果通常不是“画质差一点”，而是直接黑屏、运行时错误或驱动崩溃。
