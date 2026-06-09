# 大顾问型哔哔机使用说明

本文档面向 Motorola ADVISOR / 大顾问中文寻呼机，以及使用 ADALM-Pluto SDR 发射 POCSAG 消息的场景。当前项目默认寻呼机地址为 `0103858`，默认频率为 `150.725 MHz`，默认速率为 `1200 bps`。

> 无线发射需要遵守当地无线电管理规定。建议先使用屏蔽环境、假负载、衰减器或极低增益测试，确认频率、功率和调制正确后再做后续实验。

## 1. 设备和连接

需要准备：

- 大顾问 / Motorola ADVISOR 中文寻呼机一台
- ADALM-Pluto SDR 一台
- 适合 150 MHz 附近的天线，或实验用假负载/衰减器
- 装有 libiio 的电脑或 Linux 主机

连接方式：

1. Pluto SDR 通过 USB 接入电脑。
2. 天线或假负载接 Pluto 的 `TX` 端口。
3. 确认 Pluto 的 IIO 地址可访问，USB 直连常用 URI 是 `usb:`；当前机器枚举到的是 `usb:1.3.5`。
4. 寻呼机开机，确认电池和接收频率正常。

## 2. 默认参数

| 参数 | 默认值 | 说明 |
|---|---:|---|
| 寻呼机地址 | `0103858` | POCSAG RIC/capcode，程序内部按数值 `103858` 使用 |
| 发射频率 | `150725000 Hz` | 即 `150.725 MHz` |
| POCSAG 速率 | `1200` | 大顾问系列常见速率 |
| 功能位 | `3` | 范围 `0..3`，通常表现为不同提示音 |
| 发射次数 | `1` | 多次重复可能让机器显示“重复消息” |
| Pluto URI | `usb:` | USB 直连默认值；可用 `--uri` 修改 |
| FSK 频偏 | `4500 Hz` | 可用 `--deviation` 微调 |
| 基带采样率 | `1000000 Hz` | Pluto TX 已确认可接受的 USB 直连采样率 |
| TX 增益 | `-30 dB` | 先从低功率开始 |

## 3. 编译程序

项目提供的 C 程序在 [src/pluto_pocsag_tx.c](../src/pluto_pocsag_tx.c)。

Linux 示例：

```bash
sudo apt install cmake build-essential libiio-dev
cmake -S . -B build
cmake --build build
```

Windows 示例：

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

如果当前机器还没有 libiio，只想验证中文转换和 POCSAG 码字，可以构建 dry-run 版本：

```powershell
cmake -S . -B build-dry -DBP_PLUTO_NO_LIBIIO=ON
cmake --build build-dry --config Release
```

## 4. 先做 dry-run

建议每条消息先 dry-run，确认 payload、地址码字和预计空中时间。

```powershell
.\build\Release\pluto_pocsag_tx.exe --dry-run --message "测试Hello"
```

输出里会看到：

- `Pager payload bytes`：真正塞进 POCSAG alpha 消息的数据字节。
- `<SI>`：切到英文/ASCII 状态。
- `<SO>`：切回中文状态。
- `Address codeword`：地址和功能位生成的 POCSAG 地址码字。
- `Total bits`：本次发射的总 bit 数和预计时长。

## 5. 发射消息

使用默认地址 `0103858` 和默认频率 `150.725 MHz`：

```powershell
.\build\Release\pluto_pocsag_tx.exe --message "民航CAAC局"
```

指定所有关键参数：

```powershell
.\build\Release\pluto_pocsag_tx.exe ^
  --uri usb: ^
  --freq 150725000 ^
  --capcode 0103858 ^
  --baud 1200 ^
  --function 3 ^
  --repeat 1 ^
  --gain -30 ^
  --message "民航CAAC局"
```

Linux 写法：

```bash
./build/pluto_pocsag_tx \
  --uri usb: \
  --freq 150725000 \
  --capcode 0103858 \
  --baud 1200 \
  --function 3 \
  --repeat 1 \
  --gain -30 \
  --message "民航CAAC局"
```

如果寻呼机有提示但不显示内容，或完全不响应，可以尝试：

```powershell
.\build\Release\pluto_pocsag_tx.exe --invert --message "测试Hello"
```

## 6. 参数速查

| 参数 | 用途 |
|---|---|
| `--message TEXT` | 发送 UTF-8 文本 |
| `--msg-file PATH` | 从 UTF-8 文本文件读取消息 |
| `--freq HZ` | 发射频率，默认 `150725000` |
| `--capcode N` | 寻呼机地址，默认 `0103858` |
| `--baud N` | POCSAG 速率，默认 `1200` |
| `--function N` | 功能位 `0..3`，默认 `3` |
| `--repeat N` | 呼叫次数，默认 `1` |
| `--uri URI` | Pluto IIO URI，默认 `usb:`；多台设备时可填 `usb:1.3.5` 这类完整 URI |
| `--sample-rate HZ` | Pluto 基带采样率，默认 `1000000` |
| `--deviation HZ` | 2-FSK 频偏，默认 `4500` |
| `--gain DB` | Pluto TX 硬件增益，默认 `-30` |
| `--amplitude N` | I/Q 幅度，默认 `8192` |
| `--invert` | 反转 FSK 极性 |
| `--dry-run` | 只生成并打印 payload/码字，不发射 |
| `--raw7` | 输入已经是转换后的 7-bit payload，不再做中文转换 |
| `--start-mode cn|ascii` | 假定寻呼机初始显示状态，默认 `cn` |

## 7. 中文和英文混输转换

参考文章《使用树莓派唤醒沉睡的BP机，无需其他硬件设备》指出，大顾问中文机接收 POCSAG alpha 数据时，不是直接接收 UTF-8。它使用类似 GB2312 的中文编码方式，每个中文字符占两个字节，但 POCSAG alpha 每个字符只有 7 bit。因此需要：

1. 先把输入的 UTF-8 文本转换成 GB2312。
2. 中文双字节分别与 `0x7F` 相与，变成两个 7-bit 字节。
3. 英文、数字和常见 ASCII 符号直接作为 7-bit ASCII 发送。
4. 中文状态和英文状态混合时，用控制字符切换：
   - `SI = 0x0F`：切到英文/ASCII 状态
   - `SO = 0x0E`：切回中文状态

例子：

```text
民航
GB2312: C3 F1 BA BD
7-bit:  43 71 3A 3D
可见字符: Cq:=
```

所以只发送中文“民航”时，底层 payload 是 `Cq:=`。

混输例子：

```text
民航CAAC局
payload: C q : = <SI> C A A C <SO> ...
```

程序会自动完成以上转换。遇到 emoji、部分繁体字、生僻字或 GB2312 外字符时，程序会报错；这时需要替换成 GB2312 可表示的字。

## 8. 常见问题

### 寻呼机完全没反应

- 先确认地址是 `0103858`，频率是 `150.725 MHz`。
- 用 `--gain -40` 到 `--gain -10` 逐步调整，距离太近或过载也可能失败。
- 试试 `--invert`。
- 确认 Pluto 的 TX 端口接线正确。
- 确认寻呼机本身能接收该频点。

### 响了但显示乱码

- 先用 `--dry-run` 看 payload 是否出现 `<SI>`、`<SO>`。
- 确认没有 emoji 或 GB2312 外字符。
- 如果只发英文，可以尝试 `--start-mode ascii`。

### 显示“重复消息”

把 `--repeat` 保持为 `1`。重复次数过多时，部分机器会把后续帧识别为重复呼叫。

### 频率或速率不确定

大顾问常见 POCSAG 速率是 `1200`，但具体机器以铭牌、写频资料或实测为准。频率不确定时不要盲目扫频发射，应先查清机器接收频点。

## 9. 参考资料

- BI3AGV，Bilibili 文章：[使用树莓派唤醒沉睡的BP机，无需其他硬件设备](https://www.bilibili.com/opus/941326539207737367)
- F5OEO rpitx 项目：[https://github.com/F5OEO/rpitx](https://github.com/F5OEO/rpitx)
- BI3AGV rpitxChineseMessage 项目：[https://github.com/BI3AGV/rpitxChineseMessage](https://github.com/BI3AGV/rpitxChineseMessage)
