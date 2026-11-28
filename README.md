# 超音波門口等候看板

以 AMB82 Mini 和 HC-SR04 製作區域網路看板。超音波持續偵測到 100 公分內有物體滿 2 秒，才啟動相機、人物辨識及 RTSP。偵測不到範圍內的物體約 1 秒後，相機回到待機。

## 開發環境與相依套件

- Arduino IDE 2.x，開發板選 AMB82-MINI。
- 實作編譯環境使用 Realtek AmebaPro2 `4.0.9-build20250805`。
- WiFi、AmebaMultimedia（VideoStream、VideoStreamOverlay、StreamIO、RTSP）、AmebaNN（NNObjectDetection）及 lwIP 隨 AmebaPro2 開發板套件安裝。Arduino 編譯時會自動帶入 AmebaFileSystem。YOLOv4-tiny 預設模型由此套件提供。
- 套件由 Arduino IDE 的開發板管理員安裝。先把 [AmebaPro2 早期版本套件索引](https://github.com/Ameba-AIoT/ameba-arduino-pro2/raw/dev/Arduino_package/package_realtek_amebapro2_early_index.json) 加到偏好設定中的「額外的開發板管理員網址」，再搜尋 AmebaPro2 並安裝上述版本。若索引未列出該建置，使用已安裝的同版本環境。
- 在工具選單，NN Model Load From 選 Flash，Camera Options 選實際相機型號，Camera FCS Mode 選 Disable。

## 接線

| HC-SR04 | AMB82 Mini |
| --- | --- |
| TRIG | GPIO 2（PF_7） |
| ECHO | GPIO 1（PF_6），訊號須為 3.3 V |
| GND | GND，共地 |
| VCC | 依模組規格選 3.3 V 或 5 V |

標準 5 V 版本的 ECHO 用 1 kΩ 串到 GPIO 1，GPIO 1 再用 2 kΩ 接 GND。5 V 電源與開發板需共地。確認模組支援 3.3 V 供電且 ECHO 也是 3.3 V 時，可讓 ECHO 直接接 GPIO。

## 執行

1. 用 Arduino IDE 開啟 `DoorwayMonitor/DoorwayMonitor.ino`，在自己的本機副本填入 `wifiName` 和 `wifiPassword`。
2. 選擇 AMB82-MINI 和正確序列埠，上傳後按 RESET。序列監控使用 115200 baud。
3. 在同一個 Wi-Fi 用瀏覽器開啟序列監控印出的 `Dashboard:` 網址。看板在相機待機時仍顯示距離。
4. 把感測器和相機朝向同一區域。在 100 公分內停留超過 2 秒，等相機啟動後，把看板或序列監控顯示的 RTSP 網址貼到 VLC 的「開啟網路串流」。
5. 測試短暫遮擋和真正離開。人物漏掉最多 4 幀且未逾 600 毫秒時，沿用最後一次人物判定；再久則清除。

[Realtek AMB82 Mini 開發環境安裝文件](https://ameba-doc-arduino-sdk.readthedocs-hosted.com/en/latest/ameba_pro2/amb82-mini/Getting_Started/Getting%20Started%20with%20Ameba.html)
