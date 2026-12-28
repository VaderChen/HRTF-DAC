# ESP32-P4 5.1 / 7.1 HRTF DAC

電腦以 USB 送出 5.1 或 7.1 聲道，ESP32-P4 即時運算成雙耳立體聲，由 GY-PCM5102A 輸出到耳機或擴大機，4.3 吋觸控螢幕顯示電平與調整設定。

- 開發板：Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3（晶片 v3.x、480×800 觸控螢幕）
- DAC：GY-PCM5102A

## 接線

![P4 硬體配線圖](hardware/wiring_diagram.svg)

DAC 焊上 L 型排針，再用五條 20 cm 的公對母杜邦線接到開發板的 40-pin 母座（母頭插 DAC，公頭插開發板）。請在斷電狀態接線。

- 排針：2.54 mm、單排 6 pin、L 型（彎腳）公排針
- 裝在 DAC **正面**（有耳機座和晶片的那一面），短腳穿進 VIN～SCK 六個孔，長針朝板子外側並與板子平行
- 在背面焊接，凸出的腳剪到 2 mm 以內
- 不要裝在背面，會被外殼內的擋條擋住；長針也不要朝板子內側

| GY-PCM5102A | 開發板 40-pin 排針 | 說明 |
|---|---|---|
| VIN | 5V（pin 1 或 3） | 模組自帶穩壓 |
| GND | GND（pin 10） | |
| BCK | GPIO2（pin 8） | 位元時脈 |
| LCK（背面標 RCK） | GPIO3（pin 12） | 左右聲道時脈 |
| DIN | GPIO4（pin 14） | 音訊資料 |
| SCK | 不接線，焊正面 SCK 旁的兩個焊點接地 | 沒接地會沒聲音或有雜音 |

pin 8、10、12、14 在同一排連續排列。接 VIN 前先用電表確認是 5V，旁邊就是 3V3。

### DAC 背面焊點（必做）

背面四組焊點 H1L～H4L 出廠未焊，每組三個點：靠六個孔（SCK～VIN）的一側是 **GND**，中間是訊號，遠離六個孔的一側是 **3.3V**。

> **不要照板上的 H／L 印字焊。** 照片中這塊板（背面有 MW 標誌）的 H／L 印反了，印 H 的一側其實是 GND。背面有 GY 標誌的板子印字才是對的。焊之前先斷電，用電表找出與 GND 孔相通的那一點。

![DAC 背面焊點位置，色塊是要用焊錫連起來的兩點](hardware/dac_solder_jumpers.jpg)

色塊是要用焊錫連起來的兩點。同一組的三個點不要全部連起來，3.3V 會和 GND 短路。

| 編號 | 功能 | 焊接方式 |
|---|---|---|
| 1 | FLT 濾波器 | 中間 + **GND** |
| 2 | DEMP 去加重 | 中間 + **GND** |
| 3 | XSMT 靜音控制 | 中間 + **3.3V**（焊錯或沒焊會完全沒聲音） |
| 4 | FMT 格式 | 中間 + **GND** |

另外把正面 SCK 旁的兩個焊點短路，SCK 就會接地；或改用第六條線把 SCK 接到 GND，兩者擇一。這些焊點都建議在裝排針之前先焊好。

焊完先斷電檢查：板邊的 FLT、DEMP、FMT 孔與 GND 導通，XSMT、A3V3、VIN 孔與 GND 不導通。通電後，XSMT 孔對 GND 應約為 3.3V。

## 外殼（3D 列印）

![外殼預覽](hardware/enclosure/enclosure_preview.png)

- [`p4_local_dac_enclosure_bambu.3mf`](hardware/enclosure/p4_local_dac_enclosure_bambu.3mf)：拖進 Bambu Studio 即可切片。機身、桌面支架、4 個墊柱、1 個音效板壓片，PETG 約 264 g，設計成不用支撐。支架的 50% 填充是配重，請不要調低
- [`p4_local_dac_enclosure.step`](hardware/enclosure/p4_local_dac_enclosure.step)：供 Fusion 360、FreeCAD 等 CAD 軟體修改
- 另需：M2.5×12 沉頭螺絲 4 支、M2.5×8 沉頭螺絲 1 支、10×3 mm 橡膠腳墊 4 個。接線材料見上方「接線」

**尚未試印，部分尺寸是從照片推估。** 列印前先量：

| 量什麼 | 目前採用 |
|---|---|
| 玻璃正面到金屬固定柱頂端 | 11.5 mm（差超過 0.3 mm 要改墊柱） |
| 玻璃正面到電路板背面 | 7.45 mm（決定 USB 與按鍵開口位置） |
| 固定柱螺紋 | M2.5，深約 4 mm |
| DAC 板長寬 | 31 × 16.7 mm |
| DAC 耳機孔中心到最近的板子短邊 | 5.2 mm |
| DAC 耳機座高度／凸出板邊 | 5 mm／1.8 mm |

DAC 背面只有 5 mm 空間，排針要用裝在正面的 L 型排針，不能朝後。

機身沿著自身長邊方向滑進支架，底部前緣由兩片擋唇扣住。模擬中（未接線、板重以 106 g 估計），在螢幕上緣中央與偏側 30 mm 處持續按 300 g 都沒有翻倒；腳墊或桌面太滑時會先滑動。插拔耳機時請用另一手扶住機身。

## USB 埠

- **USB TO UART**：燒錄與看訊息
- **USB**：音效卡（USB 2.0 High-Speed）。電腦會看到「ESP32-P4 5.1 HRTF」或「ESP32-P4 7.1 HRTF」，請在系統設定成對應的聲道數、24-bit、48 kHz 或 44.1 kHz
  - macOS：「音訊 MIDI 設定」→ 選此裝置 → 設定喇叭 → 5.1 或「7.1 後環繞音效」。7.1 不會自動配好，要手動指定四個聲道再按「套用」：左環繞 → 左側、右環繞 → 右側、左後環繞 → 後方左側、右後環繞 → 後方右側
  - Windows：「聲音」→ 設定 → 5.1 環繞 或 7.1 環繞

## 編譯與燒錄

```bash
./build.sh flash      # 編譯並燒錄
./build.sh monitor    # 序列埠訊息與指令，按 h 看說明
./build.sh restore    # 還原 Waveshare 原廠韌體 (需 factory_backup/)
```

需要 ESP-IDF 6.0.1 以上。已執行過 ESP-IDF 的 `export.sh` 時使用該環境，否則使用 PlatformIO 內附的版本。也可以在專案根目錄用 `./build.sh p4 flash`。

## 模式

主頁四選一：

| 模式 | 說明 |
|---|---|
| 5.1（預設） | 環繞聲道在 ±110° |
| 7.1 | 側環繞 ±90°、後環繞 ±135°。片源是 7.1 才有差別，播 5.1 內容時會有兩個聲道沒聲音 |
| 7.1.4（試驗） | 7.1 加四個天花板聲道，共 12 聲道。天花板聲道目前以 -3 dB 併入同側的前、後聲道，還沒有高度效果。尚未在硬體上驗證 |
| BYPASS | 不做 HRTF，直接降混成立體聲，供 A/B 比較。沿用目前的聲道格式，不會重新連線；畫面上的輸入電平會停止，只顯示輸出 |

切換 5.1、7.1、7.1.4 時，USB 會斷線約 1 秒再以新的裝置連上（PID 0x4052／0x4053／0x4054），電腦端的喇叭設定要各做一次。

開發板不解碼 Dolby Atmos，由電腦解碼後以多聲道送出。在序列埠按 `p` 可列出各聲道的輸入峰值，確認電腦實際送出哪些聲道。

## 聲音設定

PROFILE 八選一：

| Profile | 特性 |
|---|---|
| Natural（預設） | 方向感與音色平衡 |
| Music | 音色最平坦 |
| Measured | 完整保留 KEMAR 實測頻譜，方向線索最強、染色也最多 |
| Large Ear | KEMAR 大耳廓 |
| HD Std | S3 版的 KEMAR Ultra-HD Std（224 taps） |
| HD Large | S3 版的 KEMAR Ultra-HD Large（224 taps，大耳廓） |
| Spherical | S3 版的 Spherical Hi-Fi Ultra（224 taps，球形頭模型） |
| Over-Ear | 耳罩式耳機用：去掉假人頭的耳廓特徵，只留左右耳的時間差與音量差，前方喇叭改為 ±22° |

HD Std、HD Large、Spherical 的直達音濾波器與 S3 韌體的係數相同（含 S3 執行期的低頻補償），7.1 需要的角度以同一套公式產生；房間、殘響、限幅等處理用 P4 版，因此整體聲音不會與 S3 完全一樣。S3 的 128-tap 模型（DF+、DF Raw）沒有收錄。

覺得前方的聲音偏高、像從頭頂傳來時，可改用 Over-Ear。耳罩式耳機的聲音會再經過自己的耳廓，與假人頭的耳廓特徵疊在一起，容易讓位置偏高。Over-Ear 使用自己的一組早期反射，天花板反射較弱；5.1 與 7.1 都適用。

主畫面的 VOLUME 與電腦的系統音量是同一個，滑桿刻度與 macOS 相同：在電腦上調，板子會跟著動；在板子上調，會以 UAC2 中斷訊息通知電腦同步。

首頁上方的卡片有五種畫面，左右滑動切換，點一下也會換到下一種，並會記住上次的選擇：

![五種視覺化：電平表、頻譜、波形、聲場、立體聲相位](hardware/visualizations.png)

圖為電腦模擬的畫面，訊號是測試音。

| 畫面 | 內容 |
|---|---|
| 電平表 | 各輸入聲道與輸出 L、R 的峰值 |
| 頻譜 | 輸出的 27 段長條圖（1/3 倍頻程，40 Hz～16 kHz），橫線為峰值 |
| 波形 | 輸出 L、R 各 20 ms，自動放大到看得清楚 |
| 聲場 | 由上往下看，各喇叭依音量發光，中間的圓點是聆聽位置，依輸出音量發光；BYPASS 時只剩中間的圓點 |
| 立體聲相位 | 越直代表越接近單聲道，越寬代表左右差異越大；下方為相關係數，負值表示左右反相 |

頻譜、波形與相位不受音量影響，小音量時一樣看得清楚。

底部右側的齒輪是設定頁，可用下拉選單選擇畫面語言（English、繁體中文、简体中文、日本語、한국어、Deutsch、Français、Español）與配色（六種），選好立即套用並會記住。序列埠訊息固定為英文。

Tune 頁可選房間（Off、Studio（預設）、Cinema、Hall），並調整殘響量、頭圍、寬度、中置、環繞、重低音、低音與高音。頭圍請用皮尺量眉上一圈的長度，會影響左右定位的準確度。

## 演算法

```
USB 24-bit ─ 直達音 + 早期反射：10 條 (5.1) 或 14 條 (7.1) 1536-tap BRIR (頻域分割卷積, 區塊 128)
           ├ 晚期殘響：16 線 FDN，雙耳相干度依 KEMAR 擴散場
           └ LFE：LR4 120 Hz
           → 音調 / 音量 → 前視限幅 → 漂移補償 (48-tap sinc) → 32-bit I2S
```

與 S3 版（預設模式）比較：

| 項目 | S3 | P4 |
|---|---|---|
| HRTF 濾波長度 | 128～224 taps | 1536 taps（含早期反射） |
| 早期反射 | 從混音後的左右耳訊號抽頭，沒有方向 | 每道反射以自己的入射方向套用實測 HRTF |
| 染色（1/3 八度標準差，Studio） | 2.83 dB（模式 0）／0.94 dB（模式 2） | 2.04 dB（Natural）／1.80 dB（Music） |
| 主聲道 60 Hz 增益（FL 到左耳，Studio） | -6.9 dB（模式 0） | +1.1 dB（Natural） |
| 輸入／輸出 | 16-bit／16-bit | 24-bit／32-bit slot |
| 重取樣 | 4 點 Hermite | 48-tap sinc，最差 SNR 107 dB |
| 過載處理 | tanh 軟削波 | 前視限幅，輸出不超過 -0.5 dBFS |

S3 模式 2 是沒有耳廓特徵的球形頭模型，所以染色最低，但前後與高低的定位線索也最少。

實機負載（Core 1，400 MHz，48 kHz，1536 taps）：5.1 約 59%，7.1 約 68%。切換設定的瞬間，單一區塊最高約 122%，由 10.7 ms 的 I2S 緩衝吸收；連續切換模式、Profile 與房間的測試中沒有斷音。畫面底部的 dropouts 會累計 USB 與 I2S 兩端的斷音次數。

## 測試

```bash
cc -O2 -std=gnu11 -Imain test_host/test_p4_dsp.c main/{fft_conv,late_reverb,resampler,brir_data,hrtf_engine,vis_dsp}.c -lm -o /tmp/test_p4 && /tmp/test_p4 main/brir_data.bin
```

`test_host/render_wav.c` 可離線渲染 5.1 或 7.1 音檔，`test_host/render_ui.c` 可在電腦上渲染儀表板畫面。

重新產生 BRIR：`python3 tools/generate_brir_p4.py --kemar-dir <KEMAR full 資料夾> --out p4_local_dac/main/brir_data.bin`（在專案根目錄執行）。

## 修改畫面文字或新增語言

文字集中在 `main/ui_text.c`，每列一個項目、每欄一種語言。新增語言時，在 `ui_text.h` 的 `ui_lang_t` 加一項，並在每列補上一欄，然後更新字型（需要 Pillow，並先編譯過一次）：

```bash
python3 ../tools/generate_ui_font.py
```

字型只包含畫面用到的字元。目前的顯示方式適用拉丁字母與中日韓文字；阿拉伯文、希伯來文、泰文、印地文等需要由右至左排列或組合字形的文字，還需要另外處理。

## 已知事項

- 已在實機與 macOS 上確認：USB 5.1 與 7.1（48 kHz）播放、模式與 Profile 切換、DAC 輸出、系統音量雙向同步。
- 尚未在實機確認：44.1 kHz、Windows。
- `CONFIG_SPIRAM_XIP_FROM_PSRAM` 必須關閉：開啟時約 20% 的開機會當機一次再自動重啟（IDF 6.1.1、晶片 v3.2），原因在 IDF 啟動流程，尚未查明。
- 調整後的設定在停止播放 3 秒後儲存；持續播放時最久延後 30 秒。

HRTF 資料來源：MIT Media Lab KEMAR（Bill Gardner、Keith Martin，1994），<https://sound.media.mit.edu/resources/KEMAR.html>

畫面字型：[Montserrat](https://github.com/JulietaUla/Montserrat) 與[思源黑體](https://github.com/adobe-fonts/source-han-sans)（SIL OFL 1.1，授權全文在 `licenses/`）
