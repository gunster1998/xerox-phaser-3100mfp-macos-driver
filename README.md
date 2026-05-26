# Xerox Phaser 3100MFP — драйвер для современного macOS (Apple Silicon)

CUPS-фильтр, собранный с нуля, который заставляет старый монохромный лазерный МФУ **Xerox Phaser 3100MFP** (2007 г., OEM — Sagem) печатать с **macOS Sequoia 15.x на Apple Silicon (arm64)** и других современных версий macOS.

## Зачем

Официальный драйвер от Xerox/Sagem последний раз обновлялся в **2008 году**, поставлялся как 32-bit Mach-O бинарь (PowerPC + Intel) и перестал работать когда Apple убрала поддержку 32-bit в Catalina (10.15, 2019). Проприетарный протокол `SAG-GDI RL` нигде не задокументирован. Под любую 64-bit macOS вендор поддержки не предоставляет.

Этот проект — реверс протокола и нативный arm64 CUPS-фильтр, написанный с нуля по найденному формату.

## Состояние

- ✅ Одностраничная печать (текст, векторная графика, растр, PDF)
- ✅ Многостраничные документы
- ✅ Floyd–Steinberg dithering (8 bpp grayscale → 1 bpp)
- ✅ Поддержка опций PPD: размер бумаги, лоток, тип носителя, EcoToner, MirrorPrint
- ✅ Появляется в **System Settings → Printers & Scanners**
- ✅ Работает из Print-диалога любого Mac-приложения (Preview, Safari, Word, Pages, Chrome…)
- ✅ Чистый C, без зависимости от устаревшей `libcupsimage`

Проверено на macOS Sequoia 15.7.3, Apple Silicon. Должно работать и на Intel-маках — фильтр просто компилится против системного `libcups`.

## Установка

Нужны Xcode Command-Line Tools (`clang`, `make`). Homebrew **не** нужен.

```sh
# Сборка
cd filter
make

# Установка фильтра в системный каталог (нужны права root, иначе CUPS его отвергнет)
sudo install -m 555 -o root -g wheel rastertosagem /usr/libexec/cups/filter/rastertosagem

# Подключите принтер по USB, узнайте его serial
lpinfo -v | grep -i xerox
# → direct usb://XEROX/Phaser%203100MFP?serial=L509236LE572792

# Добавьте очередь CUPS
sudo lpadmin -p PhaserSagem -E \
    -v "usb://XEROX/Phaser%203100MFP?serial=ВАШ_SERIAL" \
    -P Phaser3100MFP-sagem.ppd
```

После этого принтер появится в **System Settings → Printers & Scanners** и в Print-диалоге любого Mac-приложения.

## Что в репозитории

| Файл | Что это |
|---|---|
| `filter/rastertosagem.c` | сам CUPS-фильтр, ~250 строк на C |
| `filter/Makefile` | сборка / установка / удаление |
| `filter/Phaser3100MFP-sagem.ppd` | PostScript Printer Description |
| `xerox-driver/FINDINGS.md` | подробный technical writeup реверса |

## Как устроен wire-формат (коротко)

Полный байт-уровневый разбор в `xerox-driver/FINDINGS.md`. В двух словах:

```
[PJL prologue: UEL + USTATUS=OFF + DUPLEX=OFF + ENTER LANGUAGE=GDI_RL]
[SAG-GDI signature (78 ASCII байт) + 8-byte magic 10 00 02 00 00 00 00 00]

для каждой страницы:
  [0x11 block: 21 байт метаданных страницы (размер, лоток, носитель, …)]
  [0x12 block: 6-байт заголовок + RLE-кодированные строки сканирования всей страницы]
  [0x13 block: 6-байт маркер конца страницы: 13 00 00 00 00 00]

[PJL EOJ + UEL]
```

RLE на каждой строке (1 bpp данные) использует позиционный код:

* `0bbcccccc` (1 байт) — run из 0/1-пикселей длиной `cccccc` (1–63)
* `10bcccccc nnnnnnnn` (2 байта) — расширенный run длиной `cccccc + (nnnnnnnn << 6)` (до ~16 384 px)

Самая критичная PJL-команда, без которой принтер по USB stall-ит после ~50 KB:

```
@PJL ENTER LANGUAGE = GDI_RL
```

## Лицензия

Фильтр и документация — **MIT License**, см. `LICENSE`.

Реверс делался по публично распространяемому Xerox/Sagem драйверу под их собственной лицензией. В этом репозитории **нет** проприетарных бинарей, дизассемблера или извлечённого из этих драйверов кода — только наблюдения за wire-форматом и оригинальная реализация на C.

## Благодарности

Реверс сделан в одну сессию [Claude Code](https://claude.com/claude-code). Спасибо тем, кто когда-то написал Apache-licensed CUPS sample driver в cups-1.1 — это помогло срезать угол по части реализации дизеринга.

Issues и pull requests приветствуются. Особенно интересны:

* порт на Linux (фильтр должен заработать «как есть», нужно проверить);
* поддержка landscape-ориентации через PPD (сейчас работает через `lp -o landscape`);
* поддержка scanner-части МФУ (SANE backend для USB-ID 0x0924:0x3cef).
