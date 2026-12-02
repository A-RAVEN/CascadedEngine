# CEF OSR spike æŽ¢é’ˆï¼ˆcef-accelerated-osr-spikeï¼‰

ç‹¬ç«‹çš„ CEF åŠ é€Ÿç¦»å±å®¿ä¸»ï¼ŒåªéªŒè¯ã€ŒCEF å®žæ—¶å¸§èƒ½ä¸èƒ½è¿› D3D12 / Vulkan çš„ API é€šè·¯ã€ã€‚
äº§å“ä»£ç ã€æµ‹è¯•ã€ç»‘å®šé¢ä¸€è¡Œä¸æ”¹ï¼›æŽ¢é’ˆäº§ç‰©å…¨éƒ¨è½ `out/cef-spike/`ï¼Œä¸Žäº§å“ bin éš”ç¦»ã€‚

## 1. å‡†å¤‡ CEF è¿è¡Œæ—¶

```powershell
pwsh -NoProfile -ExecutionPolicy Bypass -File Test/CefOsrSpike/fetch-cef.ps1
```

- å†™æ­» CEF `158.0.6`ï¼ˆChromium 158.0.8127.89ï¼‰æ ‡å‡†åŒ…ï¼›
- ä¸‹è½½ 370,677,054 å­—èŠ‚ï¼ŒæŒ‰ç´¢å¼• sha1 `d26c98395260cec5748237018f141dbf79502b5c` æ ¡éªŒï¼›
- è§£åˆ° `out/cef/cef158/`ï¼ˆå« `include/`ã€`libcef_dll/`ã€`cmake/`ã€`Release/`ã€`Resources/`ã€`LICENSE.txt`ï¼‰ã€‚

## 2. æž„å»ºæŽ¢é’ˆ

æ ¹ `CMakeLists.txt` æœ‰ `option(CEF_OSR_SPIKE "æž„å»º CEF OSR spike æŽ¢é’ˆ" OFF)`ï¼Œé»˜è®¤ OFFï¼›
`build.py` æ²¡æœ‰ `-D` é€ä¼ é€šé“ï¼Œæ‰€ä»¥ç”¨çŽ¯å¢ƒå˜é‡å¼€å¯ï¼š

```powershell
$env:CEF_OSR_SPIKE='ON'
python build.py --config Debug --configure
```

ï¼ˆæœ¬æœº `x64-relWithDebugInfo` é¢„è®¾å­˜åœ¨æ—¢æœ‰ VS18 å·¥å…·é“¾æ··ç”¨é—®é¢˜ï¼ŒæŽ¢é’ˆç»Ÿä¸€ç”¨ Debug é¢„è®¾éªŒè¯ï¼›Debug ä¼šé“¾æŽ¥
CEF çš„ `Debug\libcef.lib`ï¼Œè½ä½è„šæœ¬ä¹ŸæŒ‰ `$<CONFIG>` å¤åˆ¶ `Debug\libcef.dll`ï¼Œä¸ä¼šæŠŠ Debug æŽ¢é’ˆå’Œ
Release è¿è¡Œåº“æ··ç”¨ã€‚ï¼‰

äº§ç‰©ï¼š

- `out/cef-spike/bin/CefOsrSpike.exe`ï¼ˆæŽ¢é’ˆï¼‰
- `out/cef-spike/libcef.dll`ã€`Resources/`ã€`LICENSE.txt` ç­‰ CEF è¿è¡Œæ—¶ï¼ˆæž„å»ºåŽç”± `stage-cef-runtime.ps1` è½ä½ï¼‰
- `out/cef-spike/resources/test-page.html`ã€`assets-static.html`

å…³é—­å¹¶æ¢å¤é»˜è®¤æž„å»ºï¼š

```powershell
$env:CEF_OSR_SPIKE='OFF'
python build.py --config Debug --configure
```

æŽ¢é’ˆçš„ exe åœ¨ `bin/` å­ç›®å½•ã€CEF è¿è¡Œæ—¶åœ¨çˆ¶ç›®å½•ï¼šexe é™æ€å¯¼å…¥çš„ `vulkan-1.dll` å…ˆè§£æžåˆ°
system32ï¼Œ`libcef.dll` ç”¨ delay-load + `AddDllDirectory` ä»Žçˆ¶ç›®å½•åŠ è½½ï¼›å¯åŠ¨æ—¥å¿—ä¼šæ‰“å°ä¸¤ä¸ªæ¨¡å—çš„çœŸå®žè·¯å¾„ã€‚

## 3. è¿è¡Œæ¨¡å¼

æ‰€æœ‰æ¨¡å¼éƒ½æ”¯æŒ `--log <æ–‡ä»¶>`ï¼ˆUTF-8 è¯»æ•°åŒæ—¶å†™æ–‡ä»¶ï¼‰ã€`--cef-root`ï¼ˆé»˜è®¤ exe çˆ¶ç›®å½•ï¼‰ã€‚

### 3.1 åŠ é€Ÿå¸§é€šè·¯ï¼ˆ1.1 / 3.1 / 4.1 / 5.1ï¼‰

```powershell
# D3D12 ç›´å¼€
out\cef-spike\bin\CefOsrSpike.exe --backend d3d12 --frames 120 --log openspec\changes\cef-accelerated-osr-spike\evidence\3.1-d3d12.txt

# Vulkanï¼šæ¯å¸§é‡å¼€
out\cef-spike\bin\CefOsrSpike.exe --backend vulkan --vulkan-strategy reopen --frames 120 --log openspec\changes\cef-accelerated-osr-spike\evidence\4.1-vulkan-reopen.txt

# Vulkanï¼šæ± åŒ–ç›®æ ‡é•œåƒï¼ˆæºå¯¼å…¥ä»æ¯å¸§é‡å¼€ï¼›Vulkan ä¸å…è®¸æŠŠæ–° HANDLE é‡å¯¼å…¥å·²æœ‰ VkDeviceMemoryï¼‰
out\cef-spike\bin\CefOsrSpike.exe --backend vulkan --vulkan-strategy pooled --frames 120 --log openspec\changes\cef-accelerated-osr-spike\evidence\4.1-vulkan-pooled.txt

# åªè®°å½•å¥æŸ„å½¢æ€ï¼ˆ1.1ï¼‰
out\cef-spike\bin\CefOsrSpike.exe --backend info --frames 120 --log openspec\changes\cef-accelerated-osr-spike\evidence\1.1-ä¸‹è½½ä¸Žéª¨æž¶.txt
```

åˆ¤æ®ï¼ˆdesign D5 / specï¼‰ï¼š

- å›žè°ƒæ•° â‰¥ 120ï¼›åŠ é€Ÿå›žè°ƒé—´éš” p95 â‰¤ 2Ã—16.667 msï¼›å›žè°ƒå†…ã€Œæ‰“å¼€+æ‹·è´+ç­‰å¾…ã€p95 â‰¤ 16.667 msï¼›
- æ¯å¸§ 5 ä¸ªé‡‡æ ·ç‚¹ä¸Žé¡µé¢å½“å‰å¸§ä¸€è‡´ï¼›åŠ¨æ€é¡µå¸§è®¡æ•°å™¨æ¡çº¹å¿…é¡»å•è°ƒå‰è¿›ï¼›
- D3D12 æ¯å¸§ `OpenSharedHandle` + æ ¡éªŒ + å±éšœ + `CopyResource` + fence CPU ç­‰å…¨éƒ¨åœ¨å›žè°ƒå†…å®Œæˆï¼›
- Vulkan æ¯å¸§å¯¼å…¥ `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT`ï¼Œ`memory_type_bits` äº¤é›†éž 0ï¼Œæºå¸ƒå±€ `GENERAL`ï¼Œ`VK_QUEUE_FAMILY_EXTERNAL` å–å¾—/é‡Šæ”¾ã€‚

### 3.2 è‡ªæ£€é—¨æŽ§ï¼ˆ1.2 / 2.1 / 3.1ï¼‰

```powershell
# ç¼“å­˜é¦–å¸§å†…å®¹ï¼šå¿…é¡»æ£€å‡ºå¸§è®¡æ•°å™¨åœæ»žï¼ˆé¢„æœŸçº¢æ€ï¼‰
out\cef-spike\bin\CefOsrSpike.exe --gate cache-handle --frames 120 --log openspec\changes\cef-accelerated-osr-spike\evidence\1.2-cache-handle.txt

# å¤š mip å¼‚å½¢å…±äº«çº¹ç†ï¼šå¿…é¡»åœ¨æ ¡éªŒå¤„æ‹’ç»å¹¶ç‚¹å MipLevels
out\cef-spike\bin\CefOsrSpike.exe --gate multi-mip-texture --log openspec\changes\cef-accelerated-osr-spike\evidence\3.1-multi-mip.txt

# æ•…æ„ä¼ é”™ device idï¼šå¿…é¡»åœ¨å¯åŠ¨æœŸæŠ¥ä¸¤ä¾§ ID ä¸ç­‰
out\cef-spike\bin\CefOsrSpike.exe --gate wrong-gpu-id --log openspec\changes\cef-accelerated-osr-spike\evidence\2.1-wrong-gpu.txt

# å…³é—­ shared textureï¼šå¿…é¡»åªæ”¶åˆ° OnPaint ä¸”è®°å½• CPU è·¯å¾„
out\cef-spike\bin\CefOsrSpike.exe --gate no-shared-texture --frames 120 --log openspec\changes\cef-accelerated-osr-spike\evidence\5.1-cpu.txt
```

é—¨æŽ§çš„ã€Œé¢„æœŸçº¢æ€ã€é€šè¿‡æ—¶é€€å‡ºç  0ï¼›çº¢æ€æ²¡æœ‰å‡ºçŽ°æ—¶é€€å‡ºç  1ã€‚

### 3.3 ç”Ÿå‘½å‘¨æœŸï¼ˆ6.1ï¼‰

```powershell
out\cef-spike\bin\CefOsrSpike.exe --mode lifecycle --lifecycle-create-destroy 20 --lifecycle-kill-renderer 3 --lifecycle-crash 1 --log openspec\changes\cef-accelerated-osr-spike\evidence\6.1-ç”Ÿå‘½å‘¨æœŸ.txt
```

åŸºçº¿ = CEF åˆå§‹åŒ–å®ŒæˆåŽã€é¦–è½®åˆ›å»ºå‰çš„åŒç±»å­è¿›ç¨‹æ•°ä¸Žä¸»è¿›ç¨‹å¥æŸ„æ•°ï¼›ç»“æŸåŽè¿›ç¨‹æ•°ä¸å¾—é«˜äºŽåŸºçº¿ã€
`GetProcessHandleCount` ä¸å¾—å‡€å¢žé•¿ï¼›æ¸²æŸ“è¿›ç¨‹æŒ‰å‘½ä»¤è¡Œ `--type=renderer` è¯†åˆ«ã€‚

### 3.4 å‰ç«¯å›žå½’ï¼ˆ6.2ï¼‰

```powershell
out\cef-spike\bin\CefOsrSpike.exe --mode compare --page test --out-dir <evidenceç›®å½•> --log openspec\changes\cef-accelerated-osr-spike\evidence\6.2-test.txt
out\cef-spike\bin\CefOsrSpike.exe --mode compare --page assets --out-dir <evidenceç›®å½•> --log openspec\changes\cef-accelerated-osr-spike\evidence\6.2-assets.txt
```

æ¯é¡µä¼šå†™ï¼š

- `6.2-<page>-cef.png`ï¼ˆCEF é™æ€å¸§ï¼‰
- `6.2-<page>-webview2.png`ï¼ˆæœ¬æœº WebView2 çŽ°æ¸²åŸºå‡†ï¼Œè®°å½•å½“å¤©è¿è¡Œæ—¶ç‰ˆæœ¬ï¼‰
- `6.2-<page>-diff.png`ï¼ˆå·®å¼‚çƒ­åŒºï¼‰
- `6.2-<page>-compare.txt`ï¼ˆ5 ä¸ªçº¯è‰²é‡‡æ ·ç‚¹é€ç‚¹ç»“æžœã€å·®å¼‚åƒç´ æ¯”ä¾‹ã€æ–‡æœ¬/æŠ—é”¯é½¿åŒºæ¯”ä¾‹ä¸Žè£å®šç†ç”±ï¼‰

## 4. å·²çŸ¥å·¥ç¨‹å–å€¼ï¼ˆä¸æ˜¯æ€§èƒ½åˆ¤æ®ï¼‰

- `windowless_frame_rate = 60`ï¼ˆå¸§é—´éš”é¢„ç®— = 16.667 msï¼›åˆ¤æ®è§ä¸Šï¼‰
- æœ€å°æ ·æœ¬ 120 å¸§ï¼ˆ60fps Ã— 2 ç§’ï¼‰
- æŽ¢é’ˆè¶…æ—¶é»˜è®¤ `max(30 ç§’, å¸§æ•°/60Ã—10 ç§’)`ï¼Œå¯ç”¨ `--timeout-seconds` è¦†ç›–
- CEF æ¯å¸§ fence ç­‰å¾…ä¸Šé™ 10 ç§’ã€Vulkan fence ç­‰å¾…ä¸Šé™ 10 ç§’ï¼ˆåªåœ¨å¤±è´¥è·¯å¾„è§¦å‘ï¼Œä¸å‚ä¸Žæ€§èƒ½åˆ¤æ®ï¼‰

