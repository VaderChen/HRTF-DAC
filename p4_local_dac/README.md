# ESP32-P4 5.1 / 7.1 HRTF DAC

電腦以 USB 送出 5.1 或 7.1 聲道，或由 iPhone、iPad、Mac 以 AirPlay 2 無線送出立體聲，ESP32-P4 即時運算成雙耳立體聲，由 GY-PCM5102A 輸出到耳機或擴大機，4.3 吋觸控螢幕顯示電平與調整設定。

- 開發板：Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3（晶片 v3.x、480×800 觸控螢幕）
- DAC：GY-PCM5102A

<p align="center">
  <a href="../assets/p4_demo.mp4"><img src="../assets/p4_demo.webp" alt="螢幕實錄：7.1.4 內容與五種視覺化" width="360"></a>
  <br><sub>實機螢幕錄影：播放 7.1.4 內容時的五種視覺化。<a href="../assets/p4_demo.mp4">觀看完整影片</a>（25 秒，無聲）</sub>
</p>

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
- [`p4_local_dac_stand_bambu.3mf`](hardware/enclosure/p4_local_dac_stand_bambu.3mf)：只有桌面支架，供單獨補印，內容與上面檔案中的支架相同
- [`p4_local_dac_enclosure.step`](hardware/enclosure/p4_local_dac_enclosure.step)：供 Fusion 360、FreeCAD 等 CAD 軟體修改
- 另需：M2.5×12 沉頭螺絲 4 支、M2.5×8 沉頭螺絲 1 支、10×3 mm 橡膠腳墊 4 個。接線材料見上方「接線」

**機身等零件已試印成功；支架尚未試印，與開發板的組裝也還沒完整確認。** 部分尺寸是從照片推估，列印前先量：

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

需要 ESP-IDF 6.1 以上。已執行過 ESP-IDF 的 `export.sh` 時使用該環境，否則使用 PlatformIO 內附的版本。也可以在專案根目錄用 `./build.sh p4 flash`。

`sdkconfig.defaults` 有更新時，先刪除 `sdkconfig` 再編譯才會套用。介面只啟用用到的 LVGL 元件與色彩格式，要使用其他元件時，在 `sdkconfig.defaults` 移除對應的 `=n`。

## 模式

主頁有「模式」與「演算法」兩個按鈕，點一下會浮出選項泡泡；在按鈕上左右滑動，可直接換到相鄰的選項，停下半秒後生效：

![主頁、模式泡泡、演算法泡泡](hardware/pickers.png)

圖為電腦模擬的畫面。

音量下方有上一首、播放／暫停、下一首三個按鈕。板子只送出指令，由播放的一方執行：

- **USB：** 等同鍵盤上的媒體鍵，電腦決定控制哪個播放程式。能不能換首由播放程式決定。
- **AirPlay：** 指令送回正在播放的手機或電腦（尚未驗證）。
- 中間的按鈕在播放中顯示暫停圖示，停止時顯示播放圖示。AirPlay 以手機告知的狀態為準；USB 的電腦不會告知，因此依收到的聲音判斷：連續 1.5 秒完全無聲視為停止。在板子上按下時立即換圖示，播放程式沒有反應時，數秒後改回實際狀態。
- 電腦睡眠、沒接 USB 或 AirPlay 未連線時，按鈕會變淡且不動作。
- 序列埠的指令是 `,`、`/`、`.`。

| 模式 | 說明 |
|---|---|
| 5.1（預設） | 環繞聲道在 ±110° |
| 7.1 | 側環繞 ±90°、後環繞 ±135°。片源是 7.1 才有差別，播 5.1 內容時會有兩個聲道沒聲音 |
| 7.1.4（試驗） | 7.1 加四個天花板聲道，共 12 聲道。天花板聲道有自己的濾波器（±45°、±135°，仰角 40°）；為了不增加太多運算與記憶體，側環繞與後環繞的房間反射縮短為 21 ms，天花板聲道為 10.7 ms。已在實機確認 12 個聲道的對應與連續播放，尚未聽測 |
| 直通（BYPASS） | 不做 HRTF，直接降混成立體聲，供 A/B 比較。沿用目前的聲音來源與聲道格式，不會重新連線；畫面上的輸入電平會停止，只顯示輸出 |
| AirPlay | 改聽 AirPlay 送來的立體聲，以前方左右喇叭做 HRTF。選 5.1、7.1 或 7.1.4 就回到 USB。實機已能開啟 Wi-Fi 設定網路，連線與播放尚未驗證 |

切換 5.1、7.1、7.1.4 時，USB 會斷線約 1 秒再以新的裝置連上（PID 0x4052／0x4053／0x4054），電腦端的喇叭設定要各做一次。

開發板不解碼 Dolby Atmos，由電腦解碼後以多聲道送出。在序列埠按 `p` 可列出各聲道的輸入峰值，確認電腦實際送出哪些聲道。

## AirPlay

![Wi-Fi 設定、連線完成、AirPlay 播放中](hardware/airplay.png)

### AirPlay 需要自行準備的檔案

Apple 裝置連線時會檢查一份固定資料（FairPlay setup 回應，580 bytes）。**本專案沒有附上這份資料，請自行處理：**

| 項目 | 說明 |
|---|---|
| 檔案 | `components/ap2_core/src/fairplay/fairplay_tables.c` |
| 內容 | `fairplay_tables.h` 宣告的 `fp_setup_replies` 與 `fp_setup_header` 兩個陣列 |
| 所屬 | 源自 Apple Inc. 的 FairPlay，法律地位由 Apple 決定；不屬於本專案，也不在 MIT 或 Apache 授權範圍內 |
| 來源 | 最早公開於 [playfair](https://github.com/EstebanKubata/playfair)（2015，FairPlay setup 的逆向工程實作）；`ap2_core` 的上游 [esp32-airplay2-surround](https://github.com/Kristian8606/esp32-airplay2-surround) v4.5.166 也含有同名檔案 |

是否取得與使用、是否符合所在地的法律，由使用者自行判斷並負責。

沒有這個檔案也能編譯：建置時會放入內容全為 0 的替代檔並顯示警告。USB 5.1／7.1／7.1.4 完全不受影響，但 iPhone、iPad、Mac 無法以 AirPlay 連線。取得檔案後，覆蓋替代檔再重新編譯即可；`.gitignore` 已排除這個檔案，不會被提交。

### 設定 Wi-Fi

圖為電腦模擬的畫面。第一次選擇 AirPlay 時設定 Wi-Fi：

1. 螢幕出現 QR code，用手機掃描，或手動加入畫面上的網路（密碼每次開機都不同）。
2. 手機會自動跳出設定頁；沒有跳出時開啟 `http://192.168.4.1`。
3. 選擇家中的 Wi-Fi、輸入密碼，按「儲存並連線」。確認能連線後才會儲存，設定用的網路隨即關閉。
4. 手機或 Mac 連到同一個 Wi-Fi，在 AirPlay 清單選擇「HRTF DAC」。

之後選 AirPlay 就會自動連線；連續 30 秒連不上時，會再次開啟設定畫面。再選一次 AirPlay 可重新顯示 Wi-Fi 狀態，點一下卡片關閉。

- 只有立體聲：iPhone、iPad 與 Mac 透過 AirPlay 送出的就是立體聲。
- 只支援 2.4 GHz Wi-Fi，由板上的 ESP32-C6 提供。Wi-Fi 密碼以明文存在板子的 Flash 中。
- 選 AirPlay 時才啟動 Wi-Fi；切回 USB 會結束 AirPlay 連線並中斷 Wi-Fi。聽 AirPlay 時 USB 仍保持連線，但電腦送來的聲音不會播出。
- 音量可在手機或板子上調整；在板子上調整時，手機的滑桿不會跟著動。切回 USB 時恢復電腦的音量。
- 模式會記住，下次開機直接連上 Wi-Fi。若上次是當機後重新啟動，會先回到 5.1。

在序列埠按 `i` 可查看狀態：

| 項目 | 意義 | 期望值 |
|---|---|---|
| `CPU: core 0 / core 1` | 兩個核心的使用率 | 都低於 85% |
| `C6 firmware` | ESP32-C6 的韌體版本 | 出廠韌體較舊，會顯示 `unknown`，仍可開啟設定用的 Wi-Fi；連不上或不穩時再考慮更新 |
| `clock` | 與 Apple 裝置的時鐘同步 | 播放時為 `ok` |
| `gaps` | 該播放時沒有資料的取樣數 | 播放中不增加 |
| `lost`、`recovered` | 即時串流遺失與補回的封包 | 兩者接近 |
| `resync` | 時間對不上而重新對齊的次數 | 播放中不增加 |
| `RAM: internal min` | 可供 DMA 使用的內部記憶體最低剩餘 | 高於 15 KB（設定 Wi-Fi 時實測 26 KB） |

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
| Over-Ear（畫面顯示「耳罩式專用」） | 耳罩式耳機專用：前方不加假人頭的耳廓特徵，喇叭角度改為 ±22°，並降低高度、修正中間聲音與房間的染色，見「Over-Ear」。尚未經過聽測 |

HD Std、HD Large、Spherical 的直達音濾波器與 S3 韌體的係數相同（含 S3 執行期的低頻補償），7.1 需要的角度以同一套公式產生；房間、殘響、限幅等處理用 P4 版，因此整體聲音不會與 S3 完全一樣。S3 的 128-tap 模型（DF+、DF Raw）沒有收錄。

覺得前方的聲音偏高、像從頭頂傳來時，可改用 Over-Ear。耳罩式耳機的聲音會再經過自己的耳廓，與假人頭的耳廓特徵疊在一起，容易讓位置偏高。Over-Ear 使用自己的一組早期反射，天花板反射較弱；所有模式都適用。前方仍偏高時，把 Tune 頁的「前方高度」往負的方向調。

畫面右上角顯示取樣率與聲道數，例如 `48 kHz / 2 ch`。聲道數是目前實際有聲音的聲道，會隨內容改變：聲道一有聲音就計入，連續安靜 30 秒後扣除；來源全部安靜超過 1 秒後再有聲音，則重新計算。沒有播放時顯示目前模式的聲道數。左邊的燈號是綠燈時可以播放；紅燈時右邊會改為顯示原因，例如 USB 未連接。

使用 USB 時，主畫面的 VOLUME 與電腦的系統音量是同一個，滑桿刻度與 macOS 相同：在電腦上調，板子會跟著動；在板子上調，會以 UAC2 中斷訊息通知電腦同步。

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

![調整頁、設定頁，以及配色與畫面旋轉選單](hardware/settings.png)

圖為電腦模擬的畫面，由左至右是調整頁、設定頁，以及設定頁的配色與畫面旋轉選單。

導覽列右側的齒輪是設定頁。亮度用滑桿調整，其餘三項的操作方式與主頁的按鈕相同，選好立即套用並會記住：

| 設定 | 選項 |
|---|---|
| 語言 | English、繁體中文、简体中文、日本語、한국어、Deutsch、Français、Español。序列埠訊息固定為英文 |
| 配色 | 明亮、自然、深邃（預設）、舒適、霓虹、極客，見下表 |
| 畫面旋轉 | 標準、90°、180°、270°，畫面依順時針方向旋轉，觸控跟著轉。標準與 180° 為直式，90° 與 270° 為橫式 |
| 亮度 | 螢幕背光 10%～100%，預設 80%，拖動時立即生效。最低為 10%，避免調到看不見畫面 |

![六種配色：明亮、自然、深邃、舒適、霓虹、極客](hardware/themes.png)

| 配色 | 色值來源 | 輸入／輸出／天花板聲道 |
|---|---|---|
| 明亮 | Apple Human Interface Guidelines | 藍／綠／紫 |
| 自然 | Google Material Design | 葉綠／土褐／天藍 |
| 深邃 | IBM Carbon | 藍／藍綠／淡紫（鄰近色） |
| 舒適 | IBM Carbon 暖灰、Material | 蜜桃／藍綠（互補色）／紫 |
| 霓虹 | IBM Carbon | 粉紅／藍／綠（三分色） |
| 極客 | GitHub Primer | 終端機綠／淡藍／紫 |

色值取自各家公開的色票，少數底色與警示色為搭配而調整或借用其他色票；與這些公司沒有合作關係。`test_host/check_themes.py` 檢查每種配色的文字對比、聲道顏色的差異，以及紅綠色覺障礙者能否分辨，修改配色後請重新執行。

![橫式畫面：主頁與調整頁](hardware/landscape.png)

圖為電腦模擬的橫式畫面。橫式的功能與直式相同，導覽列移到上方，視覺化的圖形較高。旋轉時不需重新開機，聲音不中斷。在序列埠按 `o` 也能旋轉畫面。

Tune 頁可選房間（Off、Studio（預設）、Cinema、Hall），並調整殘響量、頭圍、前方高度、寬度、中置、環繞、重低音、低音與高音。每個房間各有一組值，切換房間時滑桿跟著變，調整過的值各自記住；頭圍與前方高度依聽者而定，所有房間共用。「重設調整」只還原目前的房間，以及頭圍與前方高度。

| 房間 | 殘響時間（Over-Ear／其他 Profile） | 與 Studio 不同的預設值 |
|---|---|---|
| Off | 無，殘響滑桿不能調整 | — |
| Studio | 0.25／0.20 秒 | — |
| Cinema | 0.32／0.36 秒 | 重低音 +10 dB、環繞 +1.5 dB、高音 -1.5 dB |
| Hall | 0.90／1.00 秒 | 寬度 115%、中置 -1.5 dB、高音 -1 dB |

殘響欄的百分比是反射與殘響的量，100% 為該房間原本的量；前面的秒數是殘響時間，不隨百分比改變。

頭圍請用皮尺量眉上一圈的長度，會影響左右定位的準確度。前方高度改變前左、前右、中置直達音在 7 kHz 附近的音量（±6 dB，Q 3），所有 Profile 都適用：往負的方向調，前方的聲音聽起來較低。序列埠的指令是 `u`／`U`。

## 演算法

```
USB 24-bit ─ 中間聲音修正 (只有 Over-Ear)
           ├ 直達音 + 早期反射：10 條 (5.1) 或 14 條 (7.1) 1536-tap BRIR (頻域分割卷積, 區塊 128)
           │   7.1.4：前方 6 條 1536 taps、側與後 8 條 1024 taps、天花板 8 條 512 taps
           ├ 晚期殘響：16 線 FDN，雙耳相干度依 KEMAR 擴散場
           └ LFE：LR4 120 Hz
           → 音調 / 音量 → 前視限幅 → 漂移補償 (48-tap sinc) → 32-bit I2S
```

AirPlay 進入同一條運算路徑，相當於只有 FL、FR 的 5.1。Over-Ear 的中間聲音修正對這種立體聲音樂影響最大：

```
ESP32-C6 Wi-Fi ─ RTSP 與配對 ─ 解密、解碼、依時間戳存放 ─ 每毫秒依 Apple 時鐘取出 ─ FL / FR
```

與 S3 版（預設模式）比較：

| 項目 | S3 | P4 |
|---|---|---|
| HRTF 濾波長度 | 128～224 taps | 1536 taps（含早期反射） |
| 早期反射 | 從混音後的左右耳訊號抽頭，沒有方向 | 每道反射以自己的入射方向套用實測 HRTF |
| 染色（1/3 八度標準差，Studio） | 2.83 dB（模式 0）／0.94 dB（模式 2） | 2.04 dB（Natural）／1.80 dB（Music） |
| 主聲道 60 Hz 增益（FL 到左耳，Studio） | -6.9 dB（模式 0） | +1.8 dB（Natural） |
| 輸入／輸出 | 16-bit／16-bit | 24-bit／32-bit slot |
| 重取樣 | 4 點 Hermite | 48-tap sinc，最差 SNR 107 dB |
| 過載處理 | tanh 軟削波 | 前視限幅，輸出不超過 -0.5 dBFS |

S3 模式 2 是沒有耳廓特徵的球形頭模型，所以染色最低，但前後與高低的定位線索也最少。

實機負載（Core 1，400 MHz，48 kHz，Studio，1536 taps）：

| 模式 | 最佳化前 | 目前 |
|---|---|---|
| 5.1 | 59～62% | 42～46% |
| 7.1 | 約 68% | 50～53% |
| 7.1.4 | — | 57～62% |
| AirPlay（未播放） | — | 30～33% |

Over-Ear 多了中間聲音修正，比其他 Profile 多約 3 個百分點。切換設定的瞬間，單一區塊最高曾到 127%，由 10.7 ms 的 I2S 緩衝吸收；依序切換所有 Profile、4 種房間、各模式與 4 個方向的測試中沒有斷音。主頁底部第一排是運算負載、濾波器長度與限幅量，第二排是時脈差與斷音；斷音會累計 USB 與 I2S 兩端的次數。各項的位數固定，時脈差停在 ±999、斷音停在 99、限幅停在 -9.9 dB；時脈差與斷音的實際數值可在序列埠按 `i` 查看。Core 0（USB、畫面、指令）約 5%。

內部記憶體大多由卷積引擎使用，因此 LVGL、AirPlay 的緩衝與多數任務堆疊放在 PSRAM；會寫 flash 的 Wi-Fi 任務堆疊放在 LP RAM。USB 中斷會寫入的環形緩衝必須留在內部記憶體。

### Over-Ear

其他 Profile 在 5.1、7.1 的音色與改版前相同，可以隨時切換比較；唯一的改變是 48 kHz 時大聲約 0.7～1.1 dB，修正後與 44.1 kHz 的音量一致。Over-Ear 與其他 Profile 不同的地方：

| 項目 | 做法 |
|---|---|
| 中間的聲音 | 立體聲音樂的人聲同時從左右喇叭播出，兩邊到同一隻耳朵的時間不同，會互相抵消而產生凹陷。程式即時估計左右聲道共同的成分，只修正這一部分（約 2.5 kHz +5.4 dB、790 Hz 以下 -2.7 dB），只在單側的樂器幾乎不變 |
| 前方高度 | 前左、前右、中置的直達音在 7 kHz 降 6 dB（Q 3）。這個頻段愈強，聲音聽起來愈高 |
| 後方與天花板 | 前方維持平坦，其他方向加上 KEMAR 在該方向與正前方的頻譜差，讓前後與上下的音色有差別 |
| 房間 | 每個聲道各自修正反射造成的染色；反射與殘響切除 200 Hz 以下，反射改得較分散；重新設定三個房間的反射量與殘響長度 |

離線量測（前左與前右播放相同聲音時，頻譜與單側播放的差異，80 Hz～12 kHz 的標準差）：

| 房間 | 修正前 | 修正後 |
|---|---|---|
| Off | 2.72 dB | 1.07 dB |
| Studio | 2.20 dB | 0.83 dB |
| Cinema | 1.76 dB | 0.98 dB |

以上是濾波器的計算結果，不代表每個人聽到的效果。以聽覺定位模型模擬，後方與天花板聲道較容易與前方分開；沒有頭部追蹤時，前後混淆仍無法完全消除。

## 測試

```bash
cc -O2 -std=gnu11 -Imain test_host/test_p4_dsp.c main/{fft_conv,late_reverb,resampler,brir_data,hrtf_engine,center_eq,vis_dsp}.c -lm -o /tmp/test_p4 && /tmp/test_p4 main/brir_data.bin
```

`test_host/render_wav.c` 可離線渲染 5.1 或 7.1 音檔，`test_host/render_ui.c` 可在電腦上渲染直式與橫式的儀表板畫面，並以模擬觸控檢查按鈕、泡泡與滑動。`test_host/check_themes.py` 檢查配色。

AirPlay 的三項測試在 `test_host/airplay/`，編譯指令寫在各檔案開頭：

| 測試 | 內容 |
|---|---|
| `test_engine.c` | 以本機連線模擬傳送端，逐一比對每個取樣是否在正確時刻播出，涵蓋暫停與繼續、換歌、44.1 / 48 kHz 切換、損壞與遺失的封包、重新連線。加密與解碼以替身取代 |
| `test_rules.c` | 時間換算、緩衝區與設定網頁的輸入檢查 |
| `test_switch.c` | 任意時機切換 USB 與 AirPlay、Wi-Fi 任意斷線時，服務的啟停順序與音量歸屬 |

重新產生 BRIR：`python3 tools/generate_brir_p4.py --kemar-dir <KEMAR full 資料夾> --out p4_local_dac/main/brir_data.bin`（在專案根目錄執行）。取樣以 20-bit 區塊浮點存放，左右鏡像的直達音只存一份。

## 修改畫面文字或新增語言

文字集中在 `main/ui_text.c`，每列一個項目、每欄一種語言。新增語言時，在 `ui_text.h` 的 `ui_lang_t` 加一項，並在每列補上一欄，然後更新字型（需要 Pillow，並先編譯過一次）：

```bash
python3 ../tools/generate_ui_font.py
```

字型的每種字級只包含該字級用到的字元；項目改用其他字級，或新增項目時，請同步修改 `tools/generate_ui_font.py` 的 `USED`。目前的顯示方式適用拉丁字母與中日韓文字；阿拉伯文、希伯來文、泰文、印地文等需要由右至左排列或組合字形的文字，還需要另外處理。

## 已知事項

- 已在實機與 macOS 上確認：USB 5.1、7.1、7.1.4 播放與聲道對應，48 kHz 與 44.1 kHz，模式、Profile 與房間切換，畫面旋轉，DAC 輸出，系統音量雙向同步，AirPlay 的 Wi-Fi 設定網路。
- 尚未確認：AirPlay 的連線與播放、Windows、旋轉後的觸控位置，以及 Over-Ear、前方高度與 7.1.4 天花板聲道的聽感。
- 電腦把 5.1、7.1、7.1.4 視為不同裝置，各自記住音量；第一次切到新的模式時音量可能是最大，請先調低再播放。
- Natural 與 Large Ear 的 100 Hz 以下比中頻多約 4 dB，Measured 多約 7～9 dB；Over-Ear 是平的。比較音色時請把這一點算進去。
- `CONFIG_SPIRAM_XIP_FROM_PSRAM` 必須關閉：開啟時約 20% 的開機會當機一次再自動重啟（IDF 6.1.1、晶片 v3.2），原因在 IDF 啟動流程，尚未查明。
- 調整後的設定在停止播放 3 秒後儲存；持續播放時最久延後 30 秒。

HRTF 資料來源：MIT Media Lab KEMAR（Bill Gardner、Keith Martin，1994），<https://sound.media.mit.edu/resources/KEMAR.html>

畫面字型：[Montserrat](https://github.com/JulietaUla/Montserrat) 與[思源黑體](https://github.com/adobe-fonts/source-han-sans)（SIL OFL 1.1，授權全文在 `licenses/`）

## 授權

本專案的程式採 MIT 授權（見根目錄 `LICENSE`），以下除外：

- `components/ap2_core`、`apple_clock`、`helpers` 與 `main/airplay/airplay_identity.*`：Copyright 2026 Kristian Dimitrov，Apache License 2.0，取自 [esp32-airplay2-surround](https://github.com/Kristian8606/esp32-airplay2-surround) v4.5.166 與 [airplay-esp32](https://github.com/Kristian8606/airplay-esp32) v4.5.13；授權全文與 NOTICE 在各元件目錄。
- `components/ap2_core/src/fairplay/fairplay_tables.c` **沒有附在本專案**：內容源自 Apple FairPlay，不屬於本專案，也不在 Apache 授權範圍內，使用者需自行處理（見「AirPlay 需要自行準備的檔案」與 `components/ap2_core/NOTICE`）。
- `esp_audio_codec`（AAC、ALAC 解碼）由元件管理員下載，授權僅限用於樂鑫晶片。

AirPlay 是 Apple Inc. 的商標；本專案未經 Apple 認證，系統更新後可能失效。
