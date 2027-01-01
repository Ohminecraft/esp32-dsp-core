# Adding Effects

> **Languages**: [English](#english) | [Tiếng Việt](#tiếng-việt)

---

<a name="english"></a>

## Adding Effects (English)

A new effect is a new **block type**. The user adds blocks of it to the drawing, as many as fit. It needs no module ID, no place in a chain and no bit in the enable masks.

The example on this page is a block with one parameter that makes one side quieter than the other. The firmware does not have it. All code shown is complete.

Before you start, think about the budget: at 96 kHz one block of 256 frames has 2.67 ms per core, for all effects together. How the parts work together: [Architecture](./architecture.md).

### 1. The effect

`src/effects/balance.h`

```cpp
#ifndef BALANCE_H
#define BALANCE_H

#include "dsp_module.h"
#include <math.h>

/** Makes one side quieter: -100 % = only left, 0 = unchanged, 100 % = only right. */
class Balance : public DspModule {
    friend struct BlockParams;
public:
    void init(int32_t sampleRate, int32_t numChannels) override {
        DspModule::init(sampleRate, numChannels);
        reset();
    }
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override { _nowL = _targetL; _nowR = _targetR; }

    const char* getName() const override { return "Balance"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_BALANCE;
    uint8_t     getBlockType() const override { return BLOCK_TYPE; }

    void  setBalance(float percent) {
        _percent = fminf(fmaxf(percent, -100.0f), 100.0f);  // also stops NaN
        _targetL = fminf(1.0f, 1.0f - _percent * 0.01f);
        _targetR = fminf(1.0f, 1.0f + _percent * 0.01f);
    }
    float getBalance() const { return _percent; }

private:
    uint8_t _moduleId = 0;
    float   _percent = 0.0f;
    float   _targetL = 1.0f, _targetR = 1.0f;
    float   _nowL = 1.0f, _nowR = 1.0f;                     // follow the targets within one block: no click
};

#endif // BALANCE_H
```

`src/effects/balance.cpp`

```cpp
#include "balance.h"

void IRAM_ATTR Balance::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled || _numChannels != 2 || numSamples == 0) return;
    const float stepL = (_targetL - _nowL) / (float)numSamples;
    const float stepR = (_targetR - _nowR) / (float)numSamples;
    for (size_t i = 0; i < numSamples; i++) {
        _nowL += stepL;
        _nowR += stepR;
        samples[2 * i]     *= _nowL;
        samples[2 * i + 1] *= _nowR;
    }
    _nowL = _targetL;
    _nowR = _targetR;
}
```

- `samples` is interleaved stereo and changed in place. `numSamples` counts frames, so there are `2 * numSamples` floats.
- `process()` must not allocate, lock, wait, log, access the flash or calculate filter coefficients. No large arrays on the stack either.
- Allocate in `init()`, check the result, free it in the destructor. `init()` runs again after a change of the sample rate. For long delay lines there is `PSRAM_MALLOC()`. If there is no memory, the effect has to work without.
- The object itself takes internal memory, for every block of this type. For work buffers use `_scratchpad->buf1` to `buf5`, one block of samples each. Their contents are lost when the next effect runs, and an EQ inside your effect uses `buf5`.
- Filters are objects of `Biquad` (`helper/biquad.h`), which can calculate as biquad or as SVF. So that the user can choose, override `hasFilters()` to return true and `useFilterForm()` to hand `_filterForm` to each of them with `setForm()` and to set their coefficients again, as `exciter.cpp` does. The base class, presets and command `40` do the rest; in the app add `filters: true` to the entry in `TYPE_GROUPS`.
- An effect that delays the sound overrides `latencySamples()`, at most 960 frames. The sub path and the parallel branches of a mixer are then delayed by the same time. An effect that never does can be added to `canBeLate()` in `dsp_graph.cpp`: a branch beside it then needs no delay line in PSRAM.
- The audio task calls the setters between two blocks, so they need no lock. Limit every value there: it comes from outside.

### 2. The block type

`src/effects/dsp_graph.h`, in `enum BlockType`: a new line at the end, before `BLOCK_TYPES`. The numbers are stored in presets, so never change or remove one.

```cpp
    BLOCK_BALANCE,
```

`src/effects/dsp_pipeline.h`, next to the other effects:

```cpp
#include "balance.h"
```

### 3. Creating and storing

`src/effects/dsp_blocks.cpp`, in `struct BlockParams`. This one list is used to save a preset, to load it and to reset the block. Each entry has the value now, the value of a new block and the setter.

```cpp
    // ── Balance ──
    template <class F> static void head(F& f, Balance& b) {
        f.f32(b.getBalance(), 0.0f, [&](float v) { b.setBalance(v); });
    }
```

In `withType()`:

```cpp
        case BLOCK_BALANCE:      f(static_cast<Balance&>(m));               return true;
```

In `createBlock()`:

```cpp
        case BLOCK_BALANCE:      m = make<Balance>(id, sampleRate);               break;
```

If the effect has several of something, such as bands, look at `item()`, `count()` and `room()` of the EQ or the DRC.

### 4. Commands

`src/control/param/param_controller.cpp`. In `sendBlock()`, which reports the values to the app:

```cpp
        case BLOCK_BALANCE:
            sendParam(id, 0, static_cast<const Balance&>(*m).getBalance());
            break;
```

In `handleSetParam()`:

```cpp
        case BLOCK_BALANCE:
            if (paramId == 0) static_cast<Balance&>(*m).setBalance(fValue);
            break;
```

Use real units (dB, ms, Hz, %) in both directions. For a meter, add the block to `sendMeter()`.

### 5. The app

All in `dsp-control-app/js/`. The name of the block (`balance`) may only have small letters, because the app adds a number to it: `balance1`.

| File | Add |
|---|---|
| `graph-core.js`, `TYPE` | `BALANCE: 20`, the number from the firmware |
| `graph-core.js`, `TYPES` | `balance: [TYPE.BALANCE, 1]`, name, type and number of the first one |
| `cli-core.js`, `TYPE_GROUPS` | `[TYPE.BALANCE]: { kind: 'flat', params: { balance: { ...num(-100, 100, '%'), id: 0 } }, title: 'Balance' }` |
| `block-panels.js`, `PLAIN` | `[TYPE.BALANCE]: [[0, 'Balance', -100, 100, 1, '%']]` |
| `block-panels.js`, `panelOf()` | `case TYPE.BALANCE:` in front of `case TYPE.EXCITER:` |
| `schematic.js`, `PALETTE` | `['balance', 'Balance']` |
| `schem-core.js`, `TITLES` | `balance: 'Balance'` |

Every parameter needs an entry in `cli-core.js`, so that it can be set with a command. The same table says what goes into a file made with **Export**. If the firmware keeps a value in steps, for example as dB × 256, add the steps per unit to its entry: `grid: 256`. Without it, a file may not match what the device reports, and applying it ends with an error.

An effect with bands or modes of its own also needs an entry in `TREES`, `of()` and `items()` of `block-settings.js`. Plain parameters do not.

Raise the number after `?v=` in `index.html`.

**The menu of the TFT**, `src/control/display/menu_params.cpp`: the values in the struct `MenuTable`, `case BLOCK_BALANCE: return balance();` beside the other types there, and `case BLOCK_BALANCE: return "Balance";` in `typeName()`. Without them the display lists the effect without a name and with nothing but its switch. An effect that has no curve in `menu_curve.cpp` needs an icon for the list, in `symbolOf()` of `src/control/display/menu.cpp`: `case BLOCK_BALANCE: return Symbol::GAIN;`. For a new one add its number to `scripts/ui_fonts.sh` and `ui_draw.h`, a name to `Symbol` in `menu.h` and a line to `iconOf()` in `ui.cpp`, then run the script.

```cpp
    static List balance() {         // name, unit, smallest, largest, step, digits, how the step grows, names, read, write, when it is shown
        static const MenuParam P[] = { { "Balance", "%", -100, 100, 1, 0, EVEN, nullptr, GET(Balance, x.getBalance()), SET(Balance, x.setBalance(v)), nullptr } };
        return LIST(P);
    }
```

### 6. Tests

- `test/host/test_blocks.cpp`: a line in `edits()` with one call of every setter, and one in `builtin()`. An effect with filters also goes into the list in `filters()`:

```cpp
        case BLOCK_BALANCE: e = { EDIT(Balance, b.setBalance(-50.0f)) }; break;
```

```cpp
        case BLOCK_BALANCE: return builtin<Balance>(id);
```

- `test/host/test_cli_graph.mjs`: `balance: 'balance1'` in `TYPES`.

```bash
ONLY="blocks cli schematic schem_file menu_params display" bash test/host/run.sh
pio run -e esp32s3
pio run -e esp32
```

These tests check that the block can be created and deleted, that every parameter is stored, that every command works and that a file brings all settings back. Listen to it on the board as well: 44.1, 48 and 96 kHz, with one and with two cores, silence and full scale, switching on and off, saving and loading a preset. The load is shown on the block and by `prof on`. Compare at the same loudness, louder always sounds better.

### A new parameter for an existing effect

- `BlockParams`: at the end of `head()` or `item()`, with the value at which the effect sounds as it did before. Never move or remove an entry: older presets are read by position.
- `param_controller.cpp`: the next free number in `handleSetParam()` and `sendBlock()`.
- `cli-core.js`, with `grid` if the firmware keeps the value in steps, `block-panels.js` and `menu_params.cpp`, as above.
- `test_blocks.cpp`: a line in `edits()`.

A hidden parameter, which only the CLI has as `<block>.adv.<name>`, needs less: a `float` member with its usual value, a line `f.hidden(b._limit, 0, 24, 6);` (value, smallest, largest, usual) at the end of `head()`, and `static void changed(Balance& b)` beside it if something has to be calculated again. Preset, command and report follow from that line. In the app add it at the end of the `hidden({ ... })` list of the effect in `cli-core.js`, in the same order. For its first one, write `adv: hidden({ limit: [num(0, 24, 'dB'), 6] })` into its entry in `TYPE_GROUPS`. If another value can make the effect wrong, add a sentence that says what happens: `limit: [num(0, 24, 'dB'), 6, 'loud notes distort']`. The CLI then shows it as a warning and waits for `yes`. In `test_blocks.cpp` add a line to `HIDDEN`.

---

<a name="tiếng-việt"></a>

## Thêm Hiệu Ứng (Tiếng Việt)

Một hiệu ứng mới là một **loại khối** mới. Người dùng tự thêm bao nhiêu khối loại đó vào sơ đồ cũng được. Không cần module ID, không cần vị trí trong chain, không cần bit trong enable mask.

Ví dụ là một khối có một tham số, làm một bên nhỏ hơn bên kia. Firmware không có sẵn khối này. Toàn bộ code nằm ở phần tiếng Anh, dưới đây là việc cần làm và lý do.

Trước khi viết hãy nghĩ đến thời gian: ở 96 kHz, một block 256 frame có 2.67 ms trên mỗi nhân, dùng chung cho tất cả hiệu ứng.

### 1. [Hiệu ứng](#1-the-effect)

- `samples` là stereo xen kẽ, sửa tại chỗ. `numSamples` đếm frame, tức là có `2 * numSamples` số float.
- Trong `process()` không cấp phát bộ nhớ, không khoá, không chờ, không ghi log, không đụng đến flash, không tính hệ số filter, không để mảng lớn trên stack.
- Cấp phát trong `init()`, kiểm tra kết quả, giải phóng trong destructor. `init()` chạy lại khi đổi tần số lấy mẫu. Đường trễ dài dùng `PSRAM_MALLOC()`. Không có bộ nhớ thì hiệu ứng vẫn phải chạy được mà không cần phần đó.
- Mỗi khối chiếm bộ nhớ trong bằng kích thước đối tượng. Vùng đệm tạm dùng `_scratchpad->buf1` đến `buf5`, mỗi cái chứa một block. Nội dung mất khi hiệu ứng kế tiếp chạy, và một EQ nằm trong hiệu ứng của bạn dùng `buf5`.
- Filter là các đối tượng `Biquad` (`helper/biquad.h`), tính được theo kiểu biquad hoặc SVF. Muốn người dùng chọn được thì cho `hasFilters()` trả về true, và trong `useFilterForm()` chuyển `_filterForm` cho từng filter bằng `setForm()` rồi đặt lại hệ số, như trong `exciter.cpp`. Preset và lệnh `40` đã có sẵn trong lớp cơ sở; phía app thêm `filters: true` vào mục trong `TYPE_GROUPS`.
- Hiệu ứng có độ trễ phải khai báo `latencySamples()`, tối đa 960 frame. Đường sub và các nhánh song song vào Mixer sẽ được làm trễ theo. Hiệu ứng không bao giờ có độ trễ thì có thể thêm vào `canBeLate()` trong `dsp_graph.cpp`, khi đó nhánh chạy cạnh nó không cần đường trễ trong PSRAM.
- Task Audio gọi các setter giữa hai block nên không cần khoá. Phải giới hạn giá trị trong setter vì nó đến từ bên ngoài.
- Thay đổi gain phải chạy dần trong một block, không nhảy đột ngột, để không có tiếng lách tách.

### 2. [Loại khối](#2-the-block-type)

Thêm một dòng vào cuối `enum BlockType` trong `dsp_graph.h`, trước `BLOCK_TYPES`. Các số này nằm trong preset nên không bao giờ được đổi hoặc bỏ. Thêm `#include` vào `dsp_pipeline.h`.

### 3. [Tạo và lưu](#3-creating-and-storing)

Trong `dsp_blocks.cpp`: danh sách tham số trong `BlockParams`, một dòng trong `withType()`, một dòng trong `createBlock()`. Một danh sách duy nhất dùng cho lưu preset, nạp preset và đưa về giá trị ban đầu.

### 4. [Lệnh](#4-commands)

Trong `param_controller.cpp`: `sendBlock()` báo giá trị cho app, `handleSetParam()` nhận giá trị. Hai chiều đều dùng đơn vị thật (dB, ms, Hz, %).

### 5. [App](#5-the-app)

Bảng ở phần tiếng Anh liệt kê từng file. Tên khối chỉ gồm chữ thường vì app sẽ thêm số vào sau: `balance1`. Tham số nào cũng phải có trong `cli-core.js`, bảng đó cũng quyết định những gì được ghi vào file khi **Export**. Nếu firmware lưu giá trị theo bậc, ví dụ dB × 256, thì thêm số bậc của một đơn vị: `grid: 256`. Thiếu nó thì file có thể không khớp với giá trị thiết bị báo về, và khi Apply sẽ báo lỗi.

Hiệu ứng có band hoặc mode riêng thì cần thêm mục trong `TREES`, `of()` và `items()` của `block-settings.js`. Tham số thường thì không cần.

Nhớ tăng số sau `?v=` trong `index.html`.

Menu trên màn hình cần thêm thông số trong `src/control/display/menu_params.cpp`, code mẫu ở phần tiếng Anh. Thiếu phần này thì trên màn hình hiệu ứng không có tên và chỉ bật tắt được. Hiệu ứng không có đường cong trong `menu_curve.cpp` thì cần một icon cho danh sách, chọn trong `symbolOf()` của `src/control/display/menu.cpp`. Muốn icon mới: thêm mã của nó vào `scripts/ui_fonts.sh` và `ui_draw.h`, thêm tên vào `Symbol` trong `menu.h` và một dòng vào `iconOf()` trong `ui.cpp`, rồi chạy lại script.

### 6. [Test](#6-tests)

Thêm hai dòng vào `test_blocks.cpp` (effect có filter thì thêm cả vào danh sách trong `filters()`), một mục vào `test_cli_graph.mjs`, rồi chạy test và build cả hai môi trường. Sau đó nghe thử trên board: 44.1, 48 và 96 kHz, một nhân và hai nhân, im lặng và mức tối đa, bật tắt, lưu và nạp preset. So sánh ở cùng độ lớn, vì cái nào to hơn thì luôn nghe có vẻ hay hơn.

### [Thêm tham số cho hiệu ứng có sẵn](#a-new-parameter-for-an-existing-effect)

- `BlockParams`: thêm vào **cuối** `head()` hoặc `item()`, với giá trị khiến hiệu ứng nghe như trước đây. Không đổi chỗ, không bỏ mục nào, vì preset cũ được đọc theo vị trí.
- `param_controller.cpp`: số tiếp theo chưa dùng trong `handleSetParam()` và `sendBlock()`.
- `cli-core.js` (kèm `grid` nếu firmware lưu theo bậc), `block-panels.js`, `menu_params.cpp` và một dòng trong `edits()` của `test_blocks.cpp`.

Thông số ẩn (chỉ có trong CLI, `<khối>.adv.<tên>`) thì gọn hơn: một biến `float` với giá trị thường dùng, một dòng `f.hidden(b._limit, 0, 24, 6);` (giá trị, nhỏ nhất, lớn nhất, thường dùng) ở cuối `head()`, và `static void changed(Balance& b)` bên cạnh nếu có gì phải tính lại. Preset, lệnh và báo cáo tự có từ dòng đó. Trong app thêm vào cuối danh sách `hidden({ ... })` của hiệu ứng trong `cli-core.js`, đúng thứ tự. Nếu là thông số ẩn đầu tiên thì ghi `adv: hidden({ limit: [num(0, 24, 'dB'), 6] })` vào mục của nó trong `TYPE_GROUPS`. Nếu giá trị khác có thể làm hiệu ứng chạy sai thì thêm một câu nói rõ hậu quả: `limit: [num(0, 24, 'dB'), 6, 'loud notes distort']`, CLI sẽ hiện câu đó làm cảnh báo rồi chờ `yes`. Thêm một dòng vào `HIDDEN` trong `test_blocks.cpp`.
