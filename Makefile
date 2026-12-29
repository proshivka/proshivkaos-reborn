# Makefile — proshivkaOS NEXT
#
# Две архитектуры и три профиля сборки:
#
#   ARCH=x86   (по умолчанию)          ARCH=arm64
#     text   — текстовый shell в VGA      text   — текстовый shell в UART
#     gui    — оконный интерфейс (XP)     —
#     touch  — тач-интерфейс (мышь        touch  — тач-интерфейс (тачскрин
#              изображает палец)                   через virtio-input)
#
# Быстрый старт:
#   make run                 текстовый shell на x86 в QEMU
#   make gui-run             оконный интерфейс на x86
#   make touch-run           тач-интерфейс на x86 (мышь вместо пальца)
#   make ARCH=arm64 run      текстовый shell на ARM64 через serial
#   make ARCH=arm64 touch-run  тач-интерфейс на ARM64 — основная цель проекта
#   make ARCH=arm64 image    сырой ARM64 Linux Image (build/arm64/proshivkaos.img)
#   make ARCH=arm64 bootimg  Android boot.img под fastboot flash boot
#
# Требования:
#   x86   : nasm + кросс-тулчейн i686-elf-* (Homebrew) или i386-elf-* (MacPorts)
#   arm64 : aarch64-elf-gcc + aarch64-elf-binutils (brew install aarch64-elf-gcc)
#   оба   : qemu-system-i386 / qemu-system-aarch64
#
# ВАЖНО про macOS: системный /usr/bin/ld — это Apple ld64, он НЕ понимает
# GNU-опцию -T для ELF-линкер-скриптов. Кросс-тулчейн обязателен, фолбэк на
# хостовой ld тут не работает ни для одной из архитектур.

ARCH ?= x86

# ============================================================================
#  Тулчейн
# ============================================================================
# У GNU Make есть встроенные значения CC=cc и LD=ld, выставленные ДО чтения
# этого файла, поэтому проверять "ifeq ($(CC),)" бессмысленно — переменная
# никогда не пустая. Спрашиваем $(origin ...): 'default' значит "встроенное
# значение, пользователь его не задавал", 'command line' — "передано явно
# через make CC=...", такое не трогаем.

ifeq ($(ARCH),x86)

  AS := nasm
  ifeq ($(origin CC),default)
    ifneq (, $(shell which i686-elf-gcc 2>/dev/null))
      CC := i686-elf-gcc
    else ifneq (, $(shell which i386-elf-gcc 2>/dev/null))
      CC := i386-elf-gcc
    else
      CC := gcc
      CFLAGS_HOST_FALLBACK := -m32
    endif
  endif
  ifeq ($(origin LD),default)
    ifneq (, $(shell which i686-elf-ld 2>/dev/null))
      LD := i686-elf-ld
    else ifneq (, $(shell which i386-elf-ld 2>/dev/null))
      LD := i386-elf-ld
    else
      LD := ld
    endif
  endif

  ARCH_CFLAGS  := $(CFLAGS_HOST_FALLBACK)
  LINKER_SCRIPT := linker.ld
  LDFLAGS      := -T $(LINKER_SCRIPT) -nostdlib -m elf_i386
  ASFLAGS      := -f elf32
  QEMU         := qemu-system-i386

else ifeq ($(ARCH),x86_64)

  # Select matching GNU ELF archiver utilities on macOS and other hosts.
  # GNU make may provide the built-in AR=ar, so test its origin rather than
  # using ?= (which would leave the host archiver selected).
  ifeq ($(origin AR),default)
    ifneq (, $(shell which x86_64-elf-ar 2>/dev/null))
      AR := x86_64-elf-ar
    else ifneq (, $(shell which x86_64-none-elf-ar 2>/dev/null))
      AR := x86_64-none-elf-ar
    else ifneq (, $(shell which x86_64-linux-gnu-ar 2>/dev/null))
      AR := x86_64-linux-gnu-ar
    else
      AR := ar
    endif
  endif
  ifeq ($(origin RANLIB),undefined)
    ifneq (, $(shell which x86_64-elf-ranlib 2>/dev/null))
      RANLIB := x86_64-elf-ranlib
    else ifneq (, $(shell which x86_64-none-elf-ranlib 2>/dev/null))
      RANLIB := x86_64-none-elf-ranlib
    else ifneq (, $(shell which x86_64-linux-gnu-ranlib 2>/dev/null))
      RANLIB := x86_64-linux-gnu-ranlib
    else
      RANLIB := ranlib
    endif
  endif

  ifeq ($(origin CC),default)
    ifneq (, $(shell which x86_64-elf-gcc 2>/dev/null))
      CC := x86_64-elf-gcc
    else ifneq (, $(shell which x86_64-none-elf-gcc 2>/dev/null))
      CC := x86_64-none-elf-gcc
    else ifneq (, $(shell which x86_64-linux-gnu-gcc 2>/dev/null))
      CC := x86_64-linux-gnu-gcc
    else ifneq (, $(shell which clang 2>/dev/null))
      CC := clang
      ARCH_CC_TARGET := --target=x86_64-elf
    else
      $(error Не найден кросс-компилятор под x86_64 (x86_64-elf-gcc или clang))
    endif
  endif
  ifeq ($(origin LD),default)
    ifneq (, $(shell which x86_64-elf-ld 2>/dev/null))
      LD := x86_64-elf-ld
    else ifneq (, $(shell which x86_64-none-elf-ld 2>/dev/null))
      LD := x86_64-none-elf-ld
    else ifneq (, $(shell which x86_64-linux-gnu-ld 2>/dev/null))
      LD := x86_64-linux-gnu-ld
    else ifneq (, $(shell which ld.lld 2>/dev/null))
      LD := ld.lld
    else
      LD := x86_64-elf-ld
    endif
  endif

  ARCH_CFLAGS   := $(ARCH_CC_TARGET) -mcmodel=kernel -mno-red-zone -mgeneral-regs-only -fno-common
  LINKER_SCRIPT := arch/x86_64/linker.ld
  LDFLAGS       := -T $(LINKER_SCRIPT) -nostdlib -z max-page-size=0x1000
  QEMU          := qemu-system-x86_64

else ifeq ($(ARCH),arm64)

  # Порядок предпочтения: bare-metal тулчейны (elf/none-elf) идут первыми —
  # они не тянут заголовки и стартовый код Linux-userspace, которых у нас нет.
  ifeq ($(origin CC),default)
    ifneq (, $(shell which aarch64-elf-gcc 2>/dev/null))
      CC := aarch64-elf-gcc
    else ifneq (, $(shell which aarch64-none-elf-gcc 2>/dev/null))
      CC := aarch64-none-elf-gcc
    else ifneq (, $(shell which aarch64-linux-gnu-gcc 2>/dev/null))
      CC := aarch64-linux-gnu-gcc
    else
      $(error Не найден кросс-компилятор под aarch64. Установите: brew install aarch64-elf-gcc)
    endif
  endif
  ifeq ($(origin LD),default)
    ifneq (, $(shell which aarch64-elf-ld 2>/dev/null))
      LD := aarch64-elf-ld
    else ifneq (, $(shell which aarch64-none-elf-ld 2>/dev/null))
      LD := aarch64-none-elf-ld
    else
      LD := aarch64-linux-gnu-ld
    endif
  endif
  OBJCOPY ?= $(patsubst %-ld,%-objcopy,$(LD))

  # -mgeneral-regs-only: запретить компилятору использовать регистры FP/SIMD.
  #   В ядре они не сохраняются при переключении контекста и вдобавок по
  #   умолчанию отключены в CPACR_EL1 — обращение к ним даёт исключение.
  # -mstrict-align: не генерировать невыровненные обращения к памяти.
  #   До включения MMU вся память трактуется как Device-nGnRnE, где
  #   невыровненный доступ — гарантированный abort.
  # -fpie + -pie: образ собирается позиционно-независимым. Загрузчик
  # телефона кладёт ядро не по тому адресу, на который оно слинковано, и без
  # этого все указатели, зашитые компоновщиком в данные, оказываются
  # недействительны. Компоновщик складывает их список в .rela.dyn, а
  # arch/arm64/boot.S проходит его на старте и правит.
  # -fvisibility=hidden убирает лишнюю косвенность через GOT: все символы
  # свои, экспортировать наружу нечего.
  ARCH_CFLAGS   := -mgeneral-regs-only -mstrict-align -fno-common \
                   -fpie -fvisibility=hidden
  LINKER_SCRIPT := arch/arm64/linker.ld
  # --no-warn-rwx-segments: компоновщик предупреждает, что весь образ лежит
  # в одном сегменте с правами на чтение, запись и исполнение сразу. Для
  # обычной программы это замечание по делу, а здесь иначе и не бывает:
  # разделение прав обеспечивает MMU по таблицам страниц, которых на входе
  # ещё нет — образ разворачивается до того, как включится трансляция.
  # Предупреждение относится к тому, чего в этом слое просто не существует.
  LDFLAGS       := -T $(LINKER_SCRIPT) -nostdlib -pie --no-dynamic-linker \
                   -z notext --no-warn-rwx-segments
  QEMU          := qemu-system-aarch64

  # Параметры упаковки в Android boot.img (fastboot). Значения по умолчанию —
  # типовые для Qualcomm; под конкретный аппарат берутся из его исходников
  # ядра или из распакованного стокового boot.img.
  # Значения по умолчанию совпадают с заводскими для Redmi Note 4 (mido) —
  # они сняты с его стокового boot.img, а не взяты из общих рекомендаций.
  # Для другого аппарата их надо переопределить: самый надёжный способ
  # узнать свои — распаковать стоковый образ (magiskboot unpack boot.img).
  BOOTIMG_BASE      ?= 0x80000000
  BOOTIMG_PAGESIZE  ?= 2048
  # Своя командная строка ядру не нужна: адреса берутся из device tree, а
  # не из cmdline. Оставляем пустой, чтобы ничего не обещать загрузчику.
  BOOTIMG_CMDLINE   ?=

else
  $(error Неизвестная ARCH=$(ARCH). Допустимо: x86, x86_64, arm64)
endif

# Разрешение экрана тач-сборки — ОБЩЕЕ для обеих архитектур. 480x960 —
# портрет 2:1, как у современных телефонов. На ARM64 его получает ramfb,
# на x86 — VBE (интерфейс Bochs умеет произвольные разрешения, не только
# каноничные 640x480/800x600, поэтому портрет там тоже доступен).
# Верхняя граница — GFXFB_MAX_PIXELS (720x1440), см. gui/gfxfb.h.
# Игнорируется, если BOARD задаёт готовый фреймбуфер загрузчика (mido) —
# там разрешение диктует само железо, см. arch/arm64/boards/mido.h.
SCREEN_W ?= 400
SCREEN_H ?= 800

# Стартовое разрешение оконного интерфейса (gui / gui-run / gui-iso). Задаётся
# теми же флагами, что и у тач-сборки, но ТОЛЬКО если их передали явно:
#   make gui-run SCREEN_W=1440 SCREEN_H=900
# (по умолчанию SCREEN_W/SCREEN_H = 400x800 — это портрет тач-сборки, для окон
# он не годится). Можно и напрямую: make gui-run GUI_W=1440 GUI_H=900.
# Без флагов поведение прежнее: x86 стартует с 320x200, x86_64 — с режима,
# который выставил Limine (1920x1080). Менять разрешение можно и на лету —
# в приложении «Настройки» (A/B/C/E/F). Если режим недоступен, GUI тихо
# остаётся на том, что есть. Нужны оба числа сразу.
ifeq ($(origin GUI_W),undefined)
  ifneq ($(filter command%,$(origin SCREEN_W)),)
    GUI_W := $(SCREEN_W)
  endif
endif
ifeq ($(origin GUI_H),undefined)
  ifneq ($(filter command%,$(origin SCREEN_H)),)
    GUI_H := $(SCREEN_H)
  endif
endif
GUI_RES_FLAGS :=
GUI_LIMINE_RES :=
ifneq ($(strip $(GUI_W))$(strip $(GUI_H)),)
  ifeq ($(and $(strip $(GUI_W)),$(strip $(GUI_H))),)
    $(error Разрешение GUI задаётся парой: SCREEN_W=<ширина> SCREEN_H=<высота> (или GUI_W/GUI_H))
  endif
  ifeq ($(shell printf '%s %s' '$(strip $(GUI_W))' '$(strip $(GUI_H))' | grep -Ec '^[1-9][0-9]* [1-9][0-9]*$$'),0)
    $(error Разрешение GUI должно быть целыми положительными числами, получено: $(GUI_W)x$(GUI_H))
  endif
  GUI_RES_FLAGS  := -DPROSHIVKA_GUI_W=$(strip $(GUI_W)) -DPROSHIVKA_GUI_H=$(strip $(GUI_H))
  GUI_LIMINE_RES := $(strip $(GUI_W))x$(strip $(GUI_H))x32
endif

# Конкретная плата (имеет смысл только для ARCH=arm64). По умолчанию —
# эмулятор (arch/arm64/boards/qemu.h). BOARD=mido подключает
# arch/arm64/boards/mido.h: адреса реального Xiaomi Redmi Note 4/4X,
# взятые из мейнлайн device tree ядра Linux. См. docs/PORT_MIDO.md — там
# же честно перечислено, что уже проверено на бумаге, а что нет.
BOARD ?= qemu

# --- Конфигурация платы ------------------------------------------------
# Набор включённых возможностей лежит в configs/<плата>_defconfig, а их
# перечень с зависимостями описан в Kconfig (формат ядра Linux — если
# проект дорастёт до menuconfig, он заработает как есть).
#
# Каждая строка вида CONFIG_X=y превращается в макрос -DCONFIG_X и заодно
# решает, какие .c-файлы попадут в сборку. Держать одно в двух местах
# (список файлов в Makefile и #ifdef в коде) не пришлось: и то и другое
# выводится из одного файла.
BOARD_CONFIG := configs/$(BOARD)_defconfig

ifeq ($(ARCH),arm64)
  ifeq ($(wildcard $(BOARD_CONFIG)),)
    $(error Нет конфигурации для BOARD=$(BOARD). Ожидался файл $(BOARD_CONFIG))
  endif

  BOARD_CONFIGS := $(shell sed -n 's/^\(CONFIG_[A-Z0-9_]*\)=y$$/\1/p' $(BOARD_CONFIG))
  ARCH_CFLAGS   += $(addprefix -D,$(BOARD_CONFIGS))
endif

# Включена ли возможность: $(call cfg,TOUCH_FT5X06)
cfg = $(filter CONFIG_$(1),$(BOARD_CONFIGS))

BUILD  := build/$(ARCH)-$(BOARD)
OBJDIR := $(BUILD)/obj

# libgcc — вспомогательные функции самого компилятора. Своей libc у нас нет
# и не будет, но libgcc это не libc: там лежат вещи, которые компилятор
# подставляет САМ, когда у процессора нет подходящей инструкции. Например,
# деление 64-битного числа на 32-битном x86 (__udivdi3): аптайм в
# миллисекундах его использует, и без libgcc линковка падает.
LIBGCC := $(shell $(CC) $(ARCH_CFLAGS) -print-libgcc-file-name 2>/dev/null)

ARCH_INC := -Iarch/$(ARCH)
ifeq ($(ARCH),x86_64)
  ARCH_INC += -Iarch/x86 -Iboot/limine
endif

CFLAGS := -std=gnu11 -ffreestanding -fno-stack-protector -fno-pie -nostdlib \
          -fno-builtin -Wall -Wextra -O2 $(ARCH_CFLAGS) \
          -DPROSHIVKA_SCREEN_W=$(SCREEN_W) -DPROSHIVKA_SCREEN_H=$(SCREEN_H) \
          $(GUI_RES_FLAGS) \
          -Ihal -Ifs -Ishell -Iapps -Inet -Inet/ssh -Igui -Igui/touch $(ARCH_INC) \
          $(EXTRA_CFLAGS)

# ============================================================================
#  Списки исходников
# ============================================================================

# --- Общее ядро: не знает ни одной архитектурной подробности ---------------
CORE_SOURCES := \
    kernel/kstring.c \
    kernel/elf_loader.c \
    hal/hal_mem.c \
    hal/hal_thread.c \
    hal/hal_blk_stub.c \
    fs/ramfs.c \
    fs/ramfs_persist.c \
    shell/sh.c \
    apps/app_runtime.c \
    apps/elf_runtime.c \
    apps/hello.c \
    apps/installer.c \
    apps/poscc.c \
    apps/pkg.c \
    apps/buildsys.c \
    apps/zip.c

# --- Графика, общая для всех платформ --------------------------------------
GFX_COMMON_SOURCES := \
    gui/palette.c \
    gui/gfxfb.c \
    gui/hal_gfx.c \
    gui/font8x8.c \
    gui/font.c \
    gui/font_data.c \
    gui/icon.c \
    gui/icon_data.c

# Сглаженные шрифты растрируются на компьютере (нужен Pillow). Готовый
# gui/font_data.c лежит в репозитории, так что без Python сборка тоже идёт;
# пересобрать: make fonts
fonts:
	python3 tools/fontgen.py > gui/font_data.c
	python3 tools/icongen.py > gui/icon_data.c

ifeq ($(ARCH),x86)

  ARCH_BASE_SOURCES := \
      arch/x86/cpu.c \
      arch/x86/rtc.c \
      arch/x86/pit.c \
      arch/x86/ata_pio.c \
      hal/hal_time_x86.c

  # Текстовый профиль
  TEXT_SOURCES := $(CORE_SOURCES) \
      kernel/kernel.c kernel/panic.c \
      hal/hal_console.c hal/hal_time_x86.c arch/x86/rtc.c arch/x86/pit.c apps/app_runtime_console.c \
      arch/x86/vga.c arch/x86/font8x16_data.c arch/x86/keyboard.c arch/x86/cpu.c \
      arch/x86/ata_pio.c \
      arch/x86/pci.c arch/x86/net_rtl8139.c arch/x86/entropy.c \
      net/netcore.c net/udp.c net/dhcp.c net/dns.c net/tcp.c net/ping.c \
      net/netcmd.c net/tls.c net/http.c net/git.c \
      net/ssh/sha2.c net/ssh/ed25519.c net/ssh/chachapoly.c net/ssh/ssh.c \
	  shell/shell.c shell/shell_netcmd.c shell/lineedit.c apps/editor.c apps/pkg_net.c
  TEXT_ASM := boot/boot.asm

  # Графический бэкенд экрана и ввода
  ARCH_GFX_SOURCES := \
      arch/x86/vga13h.c arch/x86/pci.c arch/x86/vbe.c \
      arch/x86/hal_gfx_x86.c
  ARCH_INPUT_SOURCES := \
      arch/x86/keyboard.c arch/x86/mouse.c hal/hal_input_x86.c

  BOOT_ASM := boot/boot.asm

else ifeq ($(ARCH),x86_64)

  ARCH_BASE_SOURCES := \
      arch/x86_64/cpu.c \
      arch/x86_64/serial.c \
      arch/x86_64/xhci.c \
      arch/x86_64/usb_hid.c \
      arch/x86_64/ahci.c \
      arch/x86_64/rtw8821ce.c \
      arch/x86_64/rtw8821ce_fw.c \
      arch/x86/rtc.c \
      arch/x86/pit.c \
      arch/x86/pci.c \
      arch/x86/entropy.c \
      hal/hal_time_x86.c

  ARCH_BASE_SOURCES += arch/x86_64/vm.c kernel/user_mode.c

  TEXT_SOURCES := $(CORE_SOURCES) $(ARCH_BASE_SOURCES) \
      kernel/kernel.c kernel/panic.c \
      hal/hal_console_x86_64.c apps/app_runtime_console.c \
      arch/x86/font8x16_data.c arch/x86/keyboard.c \
      arch/x86/net_rtl8139.c arch/x86/entropy.c \
      net/netcore.c net/udp.c net/dhcp.c net/dns.c net/tcp.c net/ping.c \
      net/netcmd.c net/tls.c net/http.c net/git.c \
      net/ssh/sha2.c net/ssh/ed25519.c net/ssh/chachapoly.c net/ssh/ssh.c \
      shell/shell.c shell/shell_netcmd.c shell/lineedit.c apps/editor.c apps/pkg_net.c
  TEXT_ASM :=

  ARCH_GFX_SOURCES := arch/x86_64/hal_gfx_x86_64.c
  ARCH_INPUT_SOURCES := arch/x86/keyboard.c arch/x86/mouse.c hal/hal_input_x86.c

  BOOT_ASM :=
  BOOT_S   := arch/x86_64/boot.S arch/x86_64/user_entry.S

else

  ARCH_BASE_SOURCES := \
      arch/arm64/cpu.c \
      arch/arm64/fdt.c \
      arch/arm64/platform.c \
      arch/arm64/uart.c \
      arch/arm64/uart_pl011.c \
      arch/arm64/uart_msm.c \
      arch/arm64/virtio_blk.c \
      arch/arm64/mmu.c \
      arch/arm64/timer.c \
      arch/arm64/smp.c

  # Постоянный журнал есть не у всякой платы: он пишет в область ОЗУ,
  # которую устройство само исключило из общего пула. У QEMU такой нет.
  ifneq ($(call cfg,LOG_RAMOOPS),)
    ARCH_BASE_SOURCES += arch/arm64/ramoops.c arch/arm64/blackbox.c
  endif
  ifneq ($(call cfg,EARLY_FB_MARKS),)
    ARCH_BASE_SOURCES += arch/arm64/early_fb.c arch/arm64/early_con.c arch/arm64/boot_anim.c
  endif

  TEXT_SOURCES := $(CORE_SOURCES) $(ARCH_BASE_SOURCES) \
      kernel/kernel.c kernel/panic.c \
      hal/hal_console_arm64.c apps/app_runtime_console.c hal/hal_net_stub.c hal/hal_entropy_stub.c \
      net/netcore.c net/udp.c net/dhcp.c net/dns.c net/tcp.c net/ping.c \
      net/netcmd.c net/tls.c net/http.c net/git.c \
      net/ssh/sha2.c net/ssh/ed25519.c net/ssh/chachapoly.c net/ssh/ssh.c \
      shell/shell.c shell/shell_netcmd.c shell/lineedit.c apps/editor.c apps/pkg_net.c
  TEXT_ASM :=

  ARCH_GFX_SOURCES := \
      arch/arm64/fwcfg.c arch/arm64/ramfb.c arch/arm64/hal_gfx_arm64.c
  ARCH_INPUT_SOURCES := \
      arch/arm64/virtio_input.c hal/hal_input_arm64.c

  # Драйверы реального телефона подключаются только там, где они есть.
  # В сборке под эмулятор их нет вовсе — вместо них работают слабые
  # заглушки в hal/hal_input_arm64.c, и слой ввода разницы не замечает.
  ifneq ($(call cfg,TLMM_GPIO),)
    ARCH_INPUT_SOURCES += arch/arm64/tlmm.c arch/arm64/keys_gpio.c arch/arm64/reboot_msm.c
  endif
  ifneq ($(call cfg,CLK_GCC_MSM8953),)
    ARCH_INPUT_SOURCES += arch/arm64/gcc_msm8953.c
  endif
  ifneq ($(call cfg,I2C_QUP),)
    ARCH_INPUT_SOURCES += arch/arm64/i2c_qup.c arch/arm64/i2c_bitbang.c
  endif
  ifneq ($(call cfg,TOUCH_FT5X06),)
    ARCH_INPUT_SOURCES += arch/arm64/touch_ft5x06.c
  endif
  ifneq ($(call cfg,PMIC_SPMI),)
    ARCH_BASE_SOURCES += arch/arm64/spmi_msm.c arch/arm64/pmic_pm8953.c
  endif
  ifneq ($(call cfg,RPM_SMD),)
    ARCH_BASE_SOURCES += arch/arm64/smem_msm.c arch/arm64/smd_rpm.c
  endif
  ifneq ($(call cfg,USB_DWC3),)
    ARCH_BASE_SOURCES += arch/arm64/usb_dwc3.c arch/arm64/usb_pos.c
  endif
  ifneq ($(call cfg,SCM),)
    ARCH_BASE_SOURCES += arch/arm64/scm.c
  endif
  ifneq ($(call cfg,CPUFREQ_MSM8953),)
    ARCH_BASE_SOURCES += arch/arm64/cpufreq_msm8953.c
  endif
  ifneq ($(call cfg,FIRMWARE),)
    ARCH_BASE_SOURCES += arch/arm64/firmware.c arch/arm64/pil.c arch/arm64/smd.c arch/arm64/wcnss_ctrl.c arch/arm64/wlan.c arch/arm64/wlan_dxe.c arch/arm64/wlan_sta.c net/net.c net/crypto.c
  endif

  BOOT_ASM :=
  BOOT_S   := arch/arm64/boot.S arch/arm64/vectors.S

endif

# --- Оконный интерфейс (десктоп, только x86) -------------------------------
GUI_SOURCES := $(CORE_SOURCES) $(GFX_COMMON_SOURCES) $(ARCH_BASE_SOURCES) \
    $(ARCH_GFX_SOURCES) $(ARCH_INPUT_SOURCES) \
    apps/app_runtime_gfx.c \
    kernel/kernel_gui.c kernel/panic_gui.c \
    gui/window.c gui/wallpaper.c \
    gui/wallpaper_320x200.c gui/wallpaper_640x480.c gui/wallpaper_800x600.c \
    gui/cursor.c gui/gconsole.c gui/png.c gui/gif.c apps/editor.c \
    gui/terminal_app.c gui/settings_app.c gui/files_app.c gui/image_app.c gui/wm.c \
    gui/wm_tile.c gui/wm_conf.c


# User-mode syscall diagnostics share the HAL console API. GUI/touch profiles
# do not normally initialize a text console, but link its backend so the
# common user-runtime object remains linkable in every x86_64 profile.
ifeq ($(ARCH),x86_64)
  GUI_SOURCES += hal/hal_console_x86_64.c arch/x86/font8x16_data.c
endif

# Сеть в окне терминала (только x86): драйвер карты, стек и сетевые команды.
# terminal_app.c общий с тач-сборкой, поэтому сеть подключается не в нём, а
# через gui/terminal_net.c — в тач-сборке этого файла нет, и ничего не меняется.
ifneq ($(filter x86 x86_64,$(ARCH)),)
  GUI_SOURCES += arch/x86/net_rtl8139.c \
      net/netcore.c net/udp.c net/dhcp.c net/dns.c net/tcp.c net/ping.c net/netcmd.c \
      net/tls.c net/http.c net/git.c \
      net/ssh/sha2.c net/ssh/ed25519.c net/ssh/chachapoly.c net/ssh/ssh.c arch/x86/entropy.c \
      gui/terminal_net.c apps/pkg_net.c
endif

# --- Тач-интерфейс (обе архитектуры) ---------------------------------------
# Запечённые обои (gui/wallpaper_*.c) сюда НЕ входят намеренно: они
# нарисованы под landscape-разрешения 4:3 и на портретном экране телефона
# бесполезны. Фон рисуется градиентом, см. gui/touch/touch_ui.c.
TOUCH_SOURCES := $(CORE_SOURCES) $(GFX_COMMON_SOURCES) $(ARCH_BASE_SOURCES) \
    $(ARCH_GFX_SOURCES) $(ARCH_INPUT_SOURCES) \
    apps/app_runtime_gfx.c \
    kernel/kernel_touch.c kernel/panic_gui.c \
    gui/window.c gui/cursor.c gui/gconsole.c gui/terminal_app.c apps/editor.c \
    gui/png.c gui/gif.c \
    gui/touch/touch_theme.c \
    gui/touch/osk.c \
    gui/touch/app_terminal.c \
    gui/touch/app_settings.c \
    gui/touch/app_files.c \
    gui/touch/app_edit.c \
    gui/touch/app_image.c \
    gui/touch/app_about.c \
    gui/touch/app_wifi.c \
    gui/touch/touch_ui.c

ifeq ($(ARCH),x86_64)
  TOUCH_SOURCES += hal/hal_console_x86_64.c arch/x86/font8x16_data.c
endif

# ============================================================================
#  Преобразование списков исходников в объектные файлы
# ============================================================================
# Объектники складываются в build/$(ARCH)-$(BOARD)/obj/, а не рядом с исходниками:
# иначе .o от x86-сборки и от arm64-сборки перезаписывали бы друг друга,
# и "make ARCH=arm64" после "make" собирал бы франкенштейна.
obj_of = $(patsubst %.c,$(OBJDIR)/%.o,$(patsubst %.asm,$(OBJDIR)/%.o,$(patsubst %.S,$(OBJDIR)/%.o,$(1))))

# Уникализация: некоторые файлы (например arch/x86/keyboard.c) попадают в
# список дважды — линкер на дубликаты объектников ругается.
uniq = $(if $(1),$(firstword $(1)) $(call uniq,$(filter-out $(firstword $(1)),$(1))))

TEXT_OBJ  := $(call uniq,$(call obj_of,$(TEXT_SOURCES) $(TEXT_ASM) $(BOOT_S)))
GUI_OBJ   := $(call uniq,$(call obj_of,$(GUI_SOURCES) $(BOOT_ASM) $(BOOT_S)))
TOUCH_OBJ := $(call uniq,$(call obj_of,$(TOUCH_SOURCES) $(BOOT_ASM) $(BOOT_S)))

# ---- Встроенный пример PNG (docs/img/about.png) для проверки декодера ----
ABOUT_PNG_C := $(BUILD)/about_png.c
ABOUT_PNG_O := $(OBJDIR)/about_png.o

$(ABOUT_PNG_C): docs/img/about.png
	@mkdir -p $(dir $@)
	@python3 -c 'd=open("docs/img/about.png","rb").read(); print("#include <stddef.h>\n#include <stdint.h>\nconst uint8_t g_sample_about_png[] = {"); [print(",".join(str(b) for b in d[i:i+16])+",") for i in range(0,len(d),16)]; print("};\nconst size_t g_sample_about_png_len = sizeof(g_sample_about_png);")' > $@

$(ABOUT_PNG_O): $(ABOUT_PNG_C) $(CFLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

TOUCH_OBJ += $(ABOUT_PNG_O)
GUI_OBJ   += $(ABOUT_PNG_O)

# ---- Встроенный GIF-пример для Image Viewer ----
SAMPLE_GIF_C := $(BUILD)/ineffa_gif.c
SAMPLE_GIF_O := $(OBJDIR)/ineffa_gif.o

$(SAMPLE_GIF_C): docs/img/ineffa-toaster.gif
	@mkdir -p $(dir $@)
	@python3 -c 'd=open("docs/img/ineffa-toaster.gif","rb").read(); print("#include <stddef.h>\n#include <stdint.h>\nconst uint8_t g_sample_ineffa_gif[] = {"); [print(",".join(str(b) for b in d[i:i+16]) + ",") for i in range(0,len(d),16)]; print("};\nconst size_t g_sample_ineffa_gif_len = sizeof(g_sample_ineffa_gif);")' > $@

$(SAMPLE_GIF_O): $(SAMPLE_GIF_C) $(CFLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

TOUCH_OBJ += $(SAMPLE_GIF_O)
GUI_OBJ   += $(SAMPLE_GIF_O)

# ---- Второй встроенный GIF-пример для Image Viewer -----------------------
SAMPLE_DR_GIF_C := $(BUILD)/dr_gif.c
SAMPLE_DR_GIF_O := $(OBJDIR)/dr_gif.o

$(SAMPLE_DR_GIF_C): docs/img/dr.gif
	@mkdir -p $(dir $@)
	@python3 -c 'd=open("docs/img/dr.gif","rb").read(); print("#include <stddef.h>\n#include <stdint.h>\nconst uint8_t g_sample_dr_gif[] = {"); [print(",".join(str(b) for b in d[i:i+16]) + ",") for i in range(0,len(d),16)]; print("};\nconst size_t g_sample_dr_gif_len = sizeof(g_sample_dr_gif);")' > $@

$(SAMPLE_DR_GIF_O): $(SAMPLE_DR_GIF_C) $(CFLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

TOUCH_OBJ += $(SAMPLE_DR_GIF_O)

# ---- Прошивки сопроцессоров (Wi-Fi, zap-шейдер GPU) ----
# Лежат локально, не в репозитории: они подписаны под устройство и сняты с
# телефона. Каталога нет — вшивается пустой блок, и система собирается
# без них. Пересборка блока — когда меняется любой файл в каталоге.
ifneq ($(call cfg,FIRMWARE),)
  FIRMWARE_DIR  ?= $(HOME)/mido/firmware
  FIRMWARE_BLOB := $(BUILD)/firmware.bin
  FIRMWARE_OBJ  := $(OBJDIR)/fwblob.o
  FIRMWARE_DEPS := $(shell find $(FIRMWARE_DIR) -type f 2>/dev/null)

$(FIRMWARE_BLOB): tools/fwpack.py $(FIRMWARE_DEPS)
	@mkdir -p $(dir $@)
	python3 tools/fwpack.py $(FIRMWARE_DIR) $@

$(FIRMWARE_OBJ): $(FIRMWARE_BLOB)
	@mkdir -p $(dir $@)
	printf '.section .rodata.fw, "a"\n.balign 8\n.global _fw_blob_start\n_fw_blob_start:\n.incbin "%s"\n' $(abspath $(FIRMWARE_BLOB)) > $(BUILD)/fwblob.S
	$(CC) -c $(BUILD)/fwblob.S -o $@

  TOUCH_OBJ += $(FIRMWARE_OBJ)
endif

KERNEL_ELF  := $(BUILD)/kernel.elf
GUI_ELF     := $(BUILD)/kernel_gui.elf
TOUCH_ELF   := $(BUILD)/kernel_touch.elf
RAW_IMAGE   := $(BUILD)/proshivkaos.img
BOOT_IMG    := $(BUILD)/proshivkaos_boot.img
BOARD_DTS   := arch/arm64/boards/$(BOARD).dts
BOARD_DTB   := $(BUILD)/$(BOARD).dtb
PACKED_KERN := $(BUILD)/Image.gz-dtb
PACKED_RAW  := $(BUILD)/Image-dtb-uncompressed
BOOT_IMG_RAW:= $(BUILD)/proshivkaos_boot_uncompressed.img
BOOT_IMG_SWAP:= $(BUILD)/proshivkaos_boot_swap.img
ISO         := $(BUILD)/proshivkaos.iso

.PHONY: all text gui touch clean run gui-run touch-run iso gui-iso touch-iso touch-iso-run iso-run image bootimg help mido disk disk-reset test-wm test-wm-render test-kbd test-fs test-zip test-api test-cc test-pkg test-rtw test-elf test-mem pkg-server user-test-elf user-abi-check userland-libs userland-net-check test-userland-libs musl-port-check musl-build musl-hello musl-clean cxxabi-build cxxabi-check cxxabi-clean gcc-runtime-build gcc-runtime-check gcc-runtime-clean libstdcxx-build libstdcxx-check libstdcxx-clean toolchain-build toolchain-install toolchain-clean toolchain-check jmsg jmsg-package jmsg-clean

all: text

# ============================================================================
#  Правила компиляции
# ============================================================================
# -MMD -MP: рядом с каждым объектным файлом компилятор кладёт список
# заголовков, от которых тот зависит. Без этого правки в заголовке не
# вызывают пересборку, и в образ попадают устаревшие объектники — ошибка
# тем неприятная, что выглядит как ошибка в коде.
#
# Мы на ней уже обожглись: boot.S берёт адрес области журнала из
# boards/mido.h, адрес поменялся, а объектник остался старый — и система
# писала журнал по адресу, которого в новой прошивке нет. Собиралось всё
# при этом без единого замечания.
# Объекты зависят и от файла настроек платы.
#
# Без этой строки правка configs/<плата>_defconfig не пересобирала
# ничего: она меняет только -D в командной строке, а make о них не знает.
# Признак включаешь, собираешь, запускаешь — и получаешь прежний образ
# без единого намёка на то, что он прежний. Один такой заход уже потерян.
#
# То же самое с флагами из командной строки (EXTRA_CFLAGS, их передаёт
# posdev: отладочные признаки, опыты). Файл с флагами переписывается,
# только когда они изменились, и объекты от него зависят. Без этого
# «сборка с признаком» молча отдавала прежний образ — так потерян ещё один
# заход: многоядерность «не заработала», потому что её вызова в образе
# просто не было.
CFLAGS_STAMP := $(OBJDIR)/.cflags
$(shell mkdir -p $(OBJDIR); printf '%s\n' '$(subst ','\'',$(CFLAGS))' | cmp -s - $(CFLAGS_STAMP) || printf '%s\n' '$(subst ','\'',$(CFLAGS))' > $(CFLAGS_STAMP))

$(OBJDIR)/%.o: %.c $(BOARD_CONFIG) $(CFLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(OBJDIR)/%.o: %.S $(CFLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

-include $(shell find build -name '*.d' 2>/dev/null)

$(OBJDIR)/%.o: %.asm
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) $< -o $@

# ============================================================================
#  Цели сборки
# ============================================================================
# Small static ELF64 payload used to exercise CPL3 + int 0x80 from the shell.
USER_TEST_OBJ := $(OBJDIR)/tests/user_hello.o
USER_TEST_ELF := $(BUILD)/user_hello.elf
$(USER_TEST_OBJ): tests/user_hello.S $(CFLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CC) -c -ffreestanding -fno-pie -mno-red-zone $< -o $@
$(USER_TEST_ELF): $(USER_TEST_OBJ) tests/user_hello.ld
	@mkdir -p $(dir $@)
	$(LD) -T tests/user_hello.ld -nostdlib -static -o $@ $(USER_TEST_OBJ)
user-test-elf: $(USER_TEST_ELF)
	@echo "test ELF ready: $(USER_TEST_ELF)"

USER_ABI_CHECK_OBJ := $(OBJDIR)/tests/user_syscall_api.o
$(USER_ABI_CHECK_OBJ): tests/user_syscall_api.c userland/include/proshivkaos/syscall.h $(CFLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CC) -std=gnu11 -ffreestanding -fno-stack-protector -fno-pie -nostdlib \
	    -fno-builtin -Wall -Wextra -Werror -O2 -mno-red-zone \
	    -mcmodel=small -Iuserland/include -c $< -o $@
user-abi-check: $(USER_ABI_CHECK_OBJ)
	@echo "userland syscall header: compile OK"

# Reusable Ring-3 libraries are built separately from the kernel. The current
# user-mode syscall ABI and ELF test runtime are x86_64-only.
USERLAND_LIB_BUILD := build/userland-$(ARCH)/lib
USERLAND_LIB_CPPFLAGS := -Iuserland/include
USERLAND_LIB_CFLAGS := $(ARCH_CC_TARGET) -m64 -mcmodel=small -std=gnu11 -O2 \
                       -Wall -Wextra -Werror -ffreestanding -fno-builtin \
                       -fno-stack-protector -fno-pic -fno-pie
USERLAND_LIBS := $(USERLAND_LIB_BUILD)/libjson.a \
                 $(USERLAND_LIB_BUILD)/libini.a \
                 $(USERLAND_LIB_BUILD)/libwebsocket.a \
                 $(USERLAND_LIB_BUILD)/libtls.a \
                 $(USERLAND_LIB_BUILD)/libnet.a

$(USERLAND_LIB_BUILD):
	@mkdir -p $@

$(USERLAND_LIB_BUILD)/json.o: lib/libjson/json.c userland/include/proshivkaos/json.h | $(USERLAND_LIB_BUILD)
	$(CC) $(USERLAND_LIB_CPPFLAGS) $(USERLAND_LIB_CFLAGS) -c $< -o $@

$(USERLAND_LIB_BUILD)/ini.o: lib/libini/ini.c userland/include/proshivkaos/ini.h | $(USERLAND_LIB_BUILD)
	$(CC) $(USERLAND_LIB_CPPFLAGS) $(USERLAND_LIB_CFLAGS) -c $< -o $@

$(USERLAND_LIB_BUILD)/websocket.o: lib/libwebsocket/websocket.c userland/include/proshivkaos/websocket.h | $(USERLAND_LIB_BUILD)
	$(CC) $(USERLAND_LIB_CPPFLAGS) $(USERLAND_LIB_CFLAGS) -c $< -o $@

$(USERLAND_LIB_BUILD)/libjson.a: $(USERLAND_LIB_BUILD)/json.o
	$(AR) rcs $@ $^
	$(RANLIB) $@

$(USERLAND_LIB_BUILD)/libini.a: $(USERLAND_LIB_BUILD)/ini.o
	$(AR) rcs $@ $^
	$(RANLIB) $@

$(USERLAND_LIB_BUILD)/libwebsocket.a: $(USERLAND_LIB_BUILD)/websocket.o
	$(AR) rcs $@ $^
	$(RANLIB) $@


# Userland networking wrappers and the existing freestanding TLS 1.3 engine.
USERLAND_NET_CPPFLAGS := $(USERLAND_LIB_CPPFLAGS) -I. -Inet -Inet/ssh
$(USERLAND_LIB_BUILD)/net.o: lib/libnet/net.c userland/include/proshivkaos/net.h userland/include/proshivkaos/syscall.h | $(USERLAND_LIB_BUILD)
	$(CC) $(USERLAND_NET_CPPFLAGS) $(USERLAND_LIB_CFLAGS) -c $< -o $@

$(USERLAND_LIB_BUILD)/tls_engine.o: net/tls.c net/tls.h net/entropy.h net/ssh/sha2.h net/ssh/ed25519.h net/ssh/chachapoly.h | $(USERLAND_LIB_BUILD)
	$(CC) $(USERLAND_NET_CPPFLAGS) $(USERLAND_LIB_CFLAGS) -c $< -o $@

$(USERLAND_LIB_BUILD)/tls_sha2.o: net/ssh/sha2.c net/ssh/sha2.h | $(USERLAND_LIB_BUILD)
	$(CC) $(USERLAND_NET_CPPFLAGS) $(USERLAND_LIB_CFLAGS) -c $< -o $@

$(USERLAND_LIB_BUILD)/tls_ed25519.o: net/ssh/ed25519.c net/ssh/ed25519.h net/ssh/sha2.h | $(USERLAND_LIB_BUILD)
	$(CC) $(USERLAND_NET_CPPFLAGS) $(USERLAND_LIB_CFLAGS) -c $< -o $@

$(USERLAND_LIB_BUILD)/tls_chachapoly.o: net/ssh/chachapoly.c net/ssh/chachapoly.h | $(USERLAND_LIB_BUILD)
	$(CC) $(USERLAND_NET_CPPFLAGS) $(USERLAND_LIB_CFLAGS) -c $< -o $@

$(USERLAND_LIB_BUILD)/tls_entropy_user.o: lib/libtls/entropy_user.c net/entropy.h userland/include/proshivkaos/syscall.h | $(USERLAND_LIB_BUILD)
	$(CC) $(USERLAND_NET_CPPFLAGS) $(USERLAND_LIB_CFLAGS) -c $< -o $@

$(USERLAND_LIB_BUILD)/tls_api.o: lib/libtls/tls_api.c userland/include/proshivkaos/tls.h net/tls.h | $(USERLAND_LIB_BUILD)
	$(CC) $(USERLAND_NET_CPPFLAGS) $(USERLAND_LIB_CFLAGS) -c $< -o $@

$(USERLAND_LIB_BUILD)/libtls.a: $(USERLAND_LIB_BUILD)/tls_api.o $(USERLAND_LIB_BUILD)/tls_entropy_user.o $(USERLAND_LIB_BUILD)/tls_engine.o $(USERLAND_LIB_BUILD)/tls_sha2.o $(USERLAND_LIB_BUILD)/tls_ed25519.o $(USERLAND_LIB_BUILD)/tls_chachapoly.o
	$(AR) rcs $@ $^
	$(RANLIB) $@

$(USERLAND_LIB_BUILD)/libnet.a: $(USERLAND_LIB_BUILD)/net.o
	$(AR) rcs $@ $^
	$(RANLIB) $@

ifeq ($(ARCH),x86_64)
userland-libs: $(USERLAND_LIBS) userland-net-check
	@echo "userland static libraries: $(USERLAND_LIB_BUILD)"
else
userland-libs:
	@echo "userland-libs currently requires ARCH=x86_64 (Ring-3 ABI is x86_64)" >&2
	@exit 1
endif

HOSTCC ?= cc
HOST_TEST_CFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wpedantic -Iuserland/include
TEST_USERLAND_JSON_INI := build/host-test-userland-json-ini
TEST_USERLAND_WS := build/host-test-userland-websocket

# Standalone Ring-3 command-line jmsg client, linked against the reusable system libraries.
jmsg: userland-libs
	$(MAKE) -C apps/jmsg ARCH=x86_64 \
	    APP_CC=$(CC) APP_READELF=$(if $(filter x86_64-elf-gcc,$(CC)),x86_64-elf-readelf,$(if $(filter x86_64-none-elf-gcc,$(CC)),x86_64-none-elf-readelf,readelf)) \
	    APP_NM=$(if $(filter x86_64-elf-gcc,$(CC)),x86_64-elf-nm,$(if $(filter x86_64-none-elf-gcc,$(CC)),x86_64-none-elf-nm,nm))

jmsg-package: jmsg
	python3 tools/pkg_server.py --pack build/userland-x86_64/apps/jmsg.elf \
	    --name jmsg --version 1.0.0 --desc "jmsg WebSocket chat client" \
	    -o build/userland-x86_64/apps/jmsg.ppkg

jmsg-clean:
	$(MAKE) -C apps/jmsg ARCH=x86_64 clean

test-userland-libs:
	@mkdir -p build
	$(HOSTCC) $(HOST_TEST_CFLAGS) tests/userland_libs/test_json_ini.c \
	    lib/libjson/json.c lib/libini/ini.c -o $(TEST_USERLAND_JSON_INI)
	$(HOSTCC) $(HOST_TEST_CFLAGS) tests/userland_libs/test_websocket.c \
	    lib/libwebsocket/websocket.c -o $(TEST_USERLAND_WS)
	./$(TEST_USERLAND_JSON_INI)
	./$(TEST_USERLAND_WS)

USERLAND_NET_CHECK_OBJ := $(OBJDIR)/tests/userland_net_api.o
$(USERLAND_NET_CHECK_OBJ): tests/userland_libs/test_net_api.c userland/include/proshivkaos/net.h userland/include/proshivkaos/tls.h userland/include/proshivkaos/syscall.h $(CFLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CC) -std=gnu11 -ffreestanding -fno-stack-protector -fno-pie -nostdlib \
	    -fno-builtin -Wall -Wextra -Werror -O2 -mno-red-zone -mcmodel=small \
	    -Iuserland/include -c $< -o $@
userland-net-check: $(USERLAND_NET_CHECK_OBJ)
	@echo "userland networking API: compile OK"

text: $(KERNEL_ELF)
$(KERNEL_ELF): $(TEXT_OBJ) $(LINKER_SCRIPT)
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) -o $@ $(TEXT_OBJ) $(LIBGCC)
	@echo "собрано: $@"

gui: $(GUI_ELF)
$(GUI_ELF): $(GUI_OBJ) $(LINKER_SCRIPT)
ifeq ($(filter x86 x86_64,$(ARCH)),)
	$(error Профиль gui существует только для ARCH=x86 и ARCH=x86_64 — для ARM64 используйте профиль touch)
endif
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) -o $@ $(GUI_OBJ) $(LIBGCC)
	@echo "собрано: $@"

touch: $(TOUCH_ELF)
$(TOUCH_ELF): $(TOUCH_OBJ) $(LINKER_SCRIPT)
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) -o $@ $(TOUCH_OBJ) $(LIBGCC)
	@echo "собрано: $@"

# ============================================================================
#  Образы для реального железа (только ARM64)
# ============================================================================
# Сырой ARM64 Linux Image: ELF-обвязка снимается, остаётся то, что грузчик
# кладёт в память как есть. Заголовок Image уже внутри — см. arch/arm64/boot.S.
image: $(TOUCH_ELF)
ifneq ($(ARCH),arm64)
	$(error Цель image имеет смысл только для ARCH=arm64)
endif
	$(OBJCOPY) -O binary $(TOUCH_ELF) $(RAW_IMAGE)
	@echo "собрано: $(RAW_IMAGE) ($$(wc -c < $(RAW_IMAGE)) байт)"

# Всё, что нужно для Redmi Note 4/4X, одной командой. Отдельная цель — не
# синтаксический сахар: под mido меняется и BOARD (константы платы), и
# каталог сборки, и путь к образу, и перепутать их между запусками легко.
mido:
	$(MAKE) ARCH=arm64 BOARD=mido bootimg
	$(MAKE) ARCH=arm64 BOARD=mido bootimg-raw
	@echo
	@echo "Готово: build/arm64-mido/proshivkaos_boot.img"
	@echo "Проверка БЕЗ записи в память устройства:"
	@echo "    fastboot boot build/arm64-mido/proshivkaos_boot.img"

# Android boot.img — то, что принимает fastboot. Собственный упаковщик в
# tools/mkbootimg.py: формат заголовка v0 простой, а тащить ради него
# зависимость из AOSP незачем.
bootimg: $(PACKED_KERN)
	python3 tools/mkbootimg.py \
	    --kernel $(PACKED_KERN) \
	    --base $(BOOTIMG_BASE) \
	    --pagesize $(BOOTIMG_PAGESIZE) \
	    --cmdline "$(BOOTIMG_CMDLINE)" \
	    --output $(BOOT_IMG)

# Дерево устройств платы.
# -p 4096: запас свободного места внутри дерева. Загрузчик дописывает в
# него своё — узел готового экрана, командную строку, границы initrd, — и
# без запаса ему пришлось бы дерево переразмещать. Такой путь у него есть,
# но он умеет отказать ("Failed to move/resize dtb buffer"), а четыре
# килобайта ничего не стоят.
$(BOARD_DTB): $(BOARD_DTS)
	@mkdir -p $(dir $@)
	dtc -I dts -O dtb -p 4096 -o $@ $<

# Ядро в том виде, в каком его принимает загрузчик телефона: сжатое, с
# приделанным следом деревом устройств.
#
# И то и другое обязательно, причём по одной и той же причине. LK ищет
# приделанное дерево ровно двумя способами (platform/msm_shared/dev_tree.c,
# функция dev_tree_appended):
#
#   - у СЖАТОГО ядра смещение возвращает распаковщик: там, где кончился
#     поток gzip, начинается дерево;
#   - у несжатого читается 32-битное слово по смещению 0x2C.
#
# Второе — соглашение 32-битного zImage. У ARM64 Image по смещению 0x2C
# лежит зарезервированное поле, то есть ноль, и загрузчик уходит искать
# дерево в самое начало образа, где вместо него заголовок Image. Разбор
# проваливается, и загрузка кончается отказом:
#
#     ERROR: Appended Device Tree Blob not found
#
# Именно поэтому образ из несжатого Image без дерева не грузился ничем,
# кроме подмены ядра в стоковом boot.img через magiskboot: там дерево
# доставалось от стокового ядра, а сжатие делал сам magiskboot.
$(PACKED_KERN): image $(BOARD_DTB)
	gzip -n -9 -c $(RAW_IMAGE) > $(BUILD)/Image.gz
	cat $(BUILD)/Image.gz $(BOARD_DTB) > $@
	@echo "упаковано: $@ ($$(wc -c < $@) байт) = gzip(ядро) + дерево"

# ЗАЧЕМ ЗДЕСЬ -n. Флаг запрещает gzip записывать в заголовок имя исходного
# файла и время. Сборка ядра Linux ставит его по той же причине, по которой
# он понадобился нам: имя файла удлиняет заголовок на свою длину, а
# распаковщик загрузчика возвращает смещение конца потока — то самое, по
# которому он потом ищет дерево. Разъехались на длину имени — и дерево
# ищется мимо, с исходом "dtb not found" и отказом грузиться.
#
# Проверить легко: у стокового ядра Xiaomi заголовок начинается с
# 1f 8b 08 00, у нашего до этой правки было 1f 8b 08 08 — бит FNAME.

# ---------------------------------------------------------------------------
# Запасной образ: то же ядро, но БЕЗ сжатия.
#
# Загрузчик умеет и такой формат, причём он надёжнее: смещение дерева не
# вычисляется распаковщиком, а написано в образе явно. Признак формата —
# метка "UNCOMPRESSED_IMG" в начале, следом 32-битное смещение дерева от
# начала этой метки, а за 20-байтным заголовком идёт обычный ARM64 Image.
# В коде загрузчика это PATCHED_KERNEL_MAGIC, ветка "Patched kernel
# detected".
#
# Держим оба варианта: если сжатый почему-то не примут, этот проверяет ту
# же систему по пути, где ошибиться просто негде.
$(PACKED_RAW): image $(BOARD_DTB)
	@python3 -c "import struct; \
	k=open('$(RAW_IMAGE)','rb').read(); d=open('$(BOARD_DTB)','rb').read(); \
	open('$@','wb').write(b'UNCOMPRESSED_IMG'+struct.pack('<I',20+len(k))+k+d)"
	@echo "упаковано: $@ ($$(wc -c < $@) байт) = метка + ядро + дерево"

# ---------------------------------------------------------------------------
# Образ методом подмены ядра в чужом boot.img.
#
# Самый надёжный путь на этом телефоне, и вот почему. Загрузчик разборчив к
# тому, как к ядру приделано дерево устройств, и договориться с ним "с
# нуля" оказалось трудно: смещение он вычисляет распаковщиком, а в
# fastboot-пути ветки для несжатого образа у него нет вовсе. Зато рядом
# лежит boot.img, который этот же загрузчик принимает каждый день, — тот,
# с которого телефон загружается. В нём дерево лежит ровно так, как
# загрузчику нравится.
#
# Поэтому мы не собираем образ, а берём рабочий и подменяем в нём ТОЛЬКО
# ядро. Дерево, его смещение, сжатие и все поля заголовка достаются нам
# уже согласованными.
#
# Дерево при этом достаётся от системы телефона — и это не потеря, а
# приобретение: оно описывает то же железо полнее нашего, а загрузчик
# добавляет в него узел готового экрана.
#
#     make mido-swap DONOR=~/mido/boot_lineage.img
#
# DONOR — boot.img, снятый с телефона:
#     adb shell su -c 'dd if=/dev/block/bootdevice/by-name/boot' > boot_lineage.img
mido-swap: image
	@test -n "$(DONOR)" || { echo "укажите DONOR=<путь к рабочему boot.img>"; exit 1; }
	@command -v magiskboot >/dev/null || { echo "magiskboot не найден в PATH"; exit 1; }
	rm -rf $(BUILD)/swap && mkdir -p $(BUILD)/swap
	cp "$(DONOR)" $(BUILD)/swap/donor.img
	cd $(BUILD)/swap && magiskboot unpack donor.img
	cp $(RAW_IMAGE) $(BUILD)/swap/kernel
	cd $(BUILD)/swap && magiskboot repack donor.img $(notdir $(BOOT_IMG_SWAP))
	cp $(BUILD)/swap/$(notdir $(BOOT_IMG_SWAP)) $(BOOT_IMG_SWAP)
	@echo
	@echo "собрано: $(BOOT_IMG_SWAP)"
	@echo "проверка без записи:  fastboot boot $(BOOT_IMG_SWAP)"

bootimg-raw: $(PACKED_RAW)
	python3 tools/mkbootimg.py \
	    --kernel $(PACKED_RAW) \
	    --base $(BOOTIMG_BASE) \
	    --pagesize $(BOOTIMG_PAGESIZE) \
	    --cmdline "$(BOOTIMG_CMDLINE)" \
	    --output $(BOOT_IMG_RAW)

# ============================================================================
#  Запуск в QEMU
# ============================================================================
# Диск для постоянного хранения (RamFS переживает перезагрузку). Это
# обычный файл-образ: QEMU отдаёт его системе как диск — на ARM64 через
# virtio-blk, на x86 как IDE. Формат образа на обеих архитектурах один и
# тот же, так что образ можно переносить между ними.
#   make disk              создать пустой образ (если ещё нет)
#   make disk-reset        стереть и создать заново
#   make run DISK=         без диска (всё в ОЗУ, как раньше)
# Образ чистый (нулевой) — система сама отформатирует его при первом старте.
# Лежит рядом со сборкой, а не в build/, чтобы "make clean" не стирал данные.
DISK      ?= disk.img
DISK_SIZE_KB ?= 65536   # 64 МиБ: под большие файлы (хвосты в пуле кластеров)
# Запятые внутри $(if ...) разделили бы его аргументы — отсюда $(comma).
comma := ,

disk:
	@test -f "$(DISK)" || { dd if=/dev/zero of="$(DISK)" bs=1024 count=0 seek=$(DISK_SIZE_KB) 2>/dev/null && echo "создан образ диска: $(DISK) ($(DISK_SIZE_KB) КиБ)"; }

disk-reset:
	rm -f "$(DISK)"
	@$(MAKE) --no-print-directory disk DISK="$(DISK)" DISK_SIZE_KB=$(DISK_SIZE_KB)

ifeq ($(ARCH),x86)

# Диск как IDE: первый -drive if=ide становится master первичного канала.
DISK_ARGS = $(if $(DISK),-drive file=$(DISK)$(comma)format=raw$(comma)if=ide)

# Сетевая карта RTL8139 в user-режиме QEMU (NAT): шлюз 10.0.2.2, наш адрес
# 10.0.2.15. Отключить: make run NET=
NET ?= -netdev user,id=n0 -device rtl8139,netdev=n0

run: $(KERNEL_ELF) $(if $(DISK),disk)
	$(QEMU) -kernel $(KERNEL_ELF) $(DISK_ARGS) $(NET)

run-big: $(KERNEL_ELF) $(if $(DISK),disk)
	$(QEMU) -kernel $(KERNEL_ELF) $(DISK_ARGS) -display sdl $(NET)

gui-run: $(GUI_ELF) $(if $(DISK),disk)
	$(QEMU) -kernel $(GUI_ELF) $(DISK_ARGS) $(NET)

gui-run-big: $(GUI_ELF) $(if $(DISK),disk)
	$(QEMU) -kernel $(GUI_ELF) $(DISK_ARGS) -display sdl $(NET)

# На x86 пальцем работает мышь: hal_input_x86.c переводит её относительные
# смещения в те же события "нажали/ведут/отпустили", что приходят с
# тачскрина на ARM64. Удобно для быстрой отладки интерфейса.
touch-run: $(TOUCH_ELF) $(if $(DISK),disk)
	$(QEMU) -kernel $(TOUCH_ELF) $(DISK_ARGS) -display sdl

iso: $(KERNEL_ELF)
	mkdir -p $(BUILD)/isodir/boot/grub
	cp $(KERNEL_ELF) $(BUILD)/isodir/boot/kernel.elf
	echo 'menuentry "proshivkaOS NEXT" {' >  $(BUILD)/isodir/boot/grub/grub.cfg
	echo '  multiboot /boot/kernel.elf'   >> $(BUILD)/isodir/boot/grub/grub.cfg
	echo '}'                              >> $(BUILD)/isodir/boot/grub/grub.cfg
	grub-mkrescue -o $(ISO) $(BUILD)/isodir

run-iso: iso
	$(QEMU) -cdrom $(ISO)

else ifeq ($(ARCH),x86_64)

DISK_ARGS = $(if $(DISK),-drive file=$(DISK)$(comma)if=none$(comma)format=raw$(comma)id=hd0 -device ide-hd$(comma)drive=hd0$(comma)bus=ide.1)
NET ?= -netdev user,id=n0 -device rtl8139,netdev=n0
USB_ARGS ?= -device qemu-xhci -device usb-kbd -device usb-mouse

LIMINE_EFI := third_party/limine/BOOTX64.EFI
$(LIMINE_EFI):
	@mkdir -p $(dir $@)
	curl -fsSL https://raw.githubusercontent.com/limine-bootloader/limine/v8.x-binary/BOOTX64.EFI -o $@

OVMF_CODE ?= $(firstword $(wildcard \
    $(HOME)/.nix-profile/share/qemu/edk2-x86_64-code.fd \
    /opt/homebrew/share/qemu/edk2-x86_64-code.fd \
    /usr/local/share/qemu/edk2-x86_64-code.fd \
    /usr/share/OVMF/OVMF_CODE.fd \
    /usr/share/edk2/x64/OVMF_CODE.4m.fd))

define uefi_check_ovmf
	@test -n "$(OVMF_CODE)" && test -r "$(OVMF_CODE)" || { echo "Не найден OVMF (edk2-x86_64-code.fd / OVMF_CODE.fd). Задайте OVMF_CODE=..."; exit 1; }
endef

# OVMF нужен только для запуска QEMU, сборка ESP/ISO от него не зависит.
run gui-run touch-run iso-run: uefi-check-ovmf
.PHONY: uefi-check-ovmf
uefi-check-ovmf:
	$(uefi_check_ovmf)

define uefi_prepare_esp
	rm -rf $(BUILD)/esp
	mkdir -p $(BUILD)/esp/EFI/BOOT $(BUILD)/esp/boot/limine
	cp $(LIMINE_EFI) $(BUILD)/esp/EFI/BOOT/BOOTX64.EFI
	sed 's|^\( *resolution:\).*|\1 $(or $(2),1920x1080x32)|' boot/limine/limine.conf > $(BUILD)/esp/boot/limine/limine.conf
	cp $(1) $(BUILD)/esp/boot/kernel.elf
endef

run: $(KERNEL_ELF) $(LIMINE_EFI) $(if $(DISK),disk)
	$(call uefi_prepare_esp,$(KERNEL_ELF))
	$(QEMU) -machine q35 -m 512 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive format=raw,file=fat:rw:$(BUILD)/esp \
	    $(DISK_ARGS) $(NET) $(USB_ARGS) -serial mon:stdio

gui-run: $(GUI_ELF) $(LIMINE_EFI) $(if $(DISK),disk)
	$(call uefi_prepare_esp,$(GUI_ELF),$(GUI_LIMINE_RES))
	$(QEMU) -machine q35 -m 512 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive format=raw,file=fat:rw:$(BUILD)/esp \
	    $(DISK_ARGS) $(NET) $(USB_ARGS) -serial mon:stdio

touch-run: $(TOUCH_ELF) $(LIMINE_EFI) $(if $(DISK),disk)
	$(call uefi_prepare_esp,$(TOUCH_ELF))
	$(QEMU) -machine q35 -m 512 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive format=raw,file=fat:rw:$(BUILD)/esp \
	    $(DISK_ARGS) $(USB_ARGS) -display sdl -serial mon:stdio

# Загрузочный ISO для реального железа (UEFI). Годится и для CD, и для dd на
# флешку: внутри — ISO9660 + El Torito (EFI), который грузит Limine и
# передаёт управление ядру. Внешних утилит не требует (см. tools/mkiso.py).
#   make ARCH=x86_64 iso         — текстовый shell
#   make ARCH=x86_64 gui-iso     — оконный интерфейс
#   make ARCH=x86_64 touch-iso   — тач-интерфейс
iso: $(KERNEL_ELF) $(LIMINE_EFI)
	$(call uefi_prepare_esp,$(KERNEL_ELF))
	python3 tools/mkiso.py $(BUILD)/esp $(ISO)
	@echo "готово: $(ISO)"

gui-iso: $(GUI_ELF) $(LIMINE_EFI)
	$(call uefi_prepare_esp,$(GUI_ELF),$(GUI_LIMINE_RES))
	python3 tools/mkiso.py $(BUILD)/esp $(BUILD)/proshivkaos_gui.iso
	@echo "готово: $(BUILD)/proshivkaos_gui.iso"

touch-iso: $(TOUCH_ELF) $(LIMINE_EFI)
	$(call uefi_prepare_esp,$(TOUCH_ELF))
	python3 tools/mkiso.py $(BUILD)/esp $(BUILD)/proshivkaos_touch.iso
	@echo "готово: $(BUILD)/proshivkaos_touch.iso"

# Проверка ISO в QEMU с UEFI (OVMF) без записи на носитель.
iso-run: iso $(if $(DISK),disk)
	$(QEMU) -machine q35 -m 512 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -cdrom $(ISO) $(DISK_ARGS) $(NET) $(USB_ARGS) -serial mon:stdio

else

# Параметры диска (DISK, DISK_ARGS) — см. общий блок выше, в разделе "Запуск в QEMU".
DISK_ARGS  = $(if $(DISK),-drive file=$(DISK)$(comma)if=none$(comma)format=raw$(comma)id=hd0 -device virtio-blk-device$(comma)drive=hd0)

# Текстовый профиль: экрана нет вообще, вся жизнь в последовательном порту.
run: $(KERNEL_ELF) $(if $(DISK),disk)
	$(QEMU) -M virt -cpu cortex-a53 -m 256 -nographic -kernel $(KERNEL_ELF) $(DISK_ARGS)

# Тач-профиль:
#   -device ramfb                 экран (см. arch/arm64/ramfb.c)
#   -device virtio-tablet-device  тачскрин: абсолютные координаты
#   -device virtio-keyboard-device  клавиатура (экранная тоже есть, эта — для удобства)
#   -serial mon:stdio             отладочный вывод ядра в терминал
touch-run: $(TOUCH_ELF) $(if $(DISK),disk)
	$(QEMU) -M virt -cpu cortex-a53 -m 512 \
	    -kernel $(TOUCH_ELF) $(DISK_ARGS) \
	    -device ramfb \
	    -device virtio-tablet-device \
	    -device virtio-keyboard-device \
	    -serial mon:stdio

# То же самое, но из сырого Image — проверка, что образ для реального
# железа собран правильно и грузится так же, как ELF.
image-run: image $(if $(DISK),disk)
	$(QEMU) -M virt -cpu cortex-a53 -m 512 \
	    -kernel $(RAW_IMAGE) $(DISK_ARGS) \
	    -device ramfb \
	    -device virtio-tablet-device \
	    -device virtio-keyboard-device \
	    -serial mon:stdio

LIMINE_AA64_EFI := third_party/limine/BOOTAA64.EFI
$(LIMINE_AA64_EFI):
	@mkdir -p $(dir $@)
	curl -fsSL https://raw.githubusercontent.com/limine-bootloader/limine/v8.x-binary/BOOTAA64.EFI -o $@

AA64_UEFI_CODE ?= $(firstword $(wildcard \
    $(HOME)/.nix-profile/share/qemu/edk2-aarch64-code.fd \
    /opt/homebrew/share/qemu/edk2-aarch64-code.fd \
    /usr/local/share/qemu/edk2-aarch64-code.fd \
    /usr/share/AAVMF/AAVMF_CODE.fd \
    /usr/share/edk2/aarch64/QEMU_EFI.fd))

# Загрузочный UEFI ISO для QEMU ARM64 (и устройств с ARM64 UEFI):
# Limine BOOTAA64.EFI грузит сырой ARM64 Image по протоколу Linux.
touch-iso: image $(LIMINE_AA64_EFI)
	rm -rf $(BUILD)/esp
	mkdir -p $(BUILD)/esp/EFI/BOOT $(BUILD)/esp/boot/limine
	cp $(LIMINE_AA64_EFI) $(BUILD)/esp/EFI/BOOT/BOOTAA64.EFI
	cp $(RAW_IMAGE) $(BUILD)/esp/boot/proshivkaos.img
	printf 'timeout: 1\n\n/proshivkaOS NEXT (ARM64 Touch)\n    protocol: linux\n    path: boot():/boot/proshivkaos.img\n' > $(BUILD)/esp/boot/limine/limine.conf
	python3 tools/mkiso.py $(BUILD)/esp $(BUILD)/proshivkaos_touch.iso
	@echo "готово: $(BUILD)/proshivkaos_touch.iso"

touch-iso-run: touch-iso $(if $(DISK),disk)
	@test -n "$(AA64_UEFI_CODE)" && test -r "$(AA64_UEFI_CODE)" || { echo "Не найден ARM64 UEFI (edk2-aarch64-code.fd / AAVMF_CODE.fd). Задайте AA64_UEFI_CODE=..."; exit 1; }
	$(QEMU) -M virt -cpu cortex-a53 -m 512 \
	    -drive if=pflash,format=raw,readonly=on,file=$(AA64_UEFI_CODE) \
	    -cdrom $(BUILD)/proshivkaos_touch.iso $(DISK_ARGS) \
	    -device ramfb \
	    -device virtio-tablet-device \
	    -device virtio-keyboard-device \
	    -serial mon:stdio

endif

# ============================================================================
#  Проверка слоя сохранения на хосте (без QEMU и кросс-компилятора)
# ============================================================================
HOSTCC ?= cc
test-wm:
	@mkdir -p build
	$(HOSTCC) -std=gnu11 -Wall -Wextra -O2 -Igui \
	    tools/wm_tile_test.c gui/wm_tile.c gui/wm_conf.c -o build/wm_tile_test
	./build/wm_tile_test

test-kbd:
	@mkdir -p build/kbt
	cp arch/x86/keyboard.c build/kbt/keyboard.c
	$(HOSTCC) -std=gnu11 -Wall -Wextra -Itools/testinc -Ihal tools/keyboard_layout_test.c build/kbt/keyboard.c -o build/kbt/test
	./build/kbt/test

test-wm-render:
	sh tools/wm_render_check.sh 800x600 1 2 3

test-fs:
	@mkdir -p build
	$(HOSTCC) -std=gnu11 -Wall -Wextra -O2 -Ihal -Ifs \
	    tools/ramfs_persist_test.c fs/ramfs.c fs/ramfs_persist.c -o build/ramfs_persist_test
	./build/ramfs_persist_test

test-zip:
	@mkdir -p build
	$(HOSTCC) -std=gnu11 -Wall -Wextra -Werror -O2 -Ihal -Ifs -Iapps \
	    tools/zip_test.c apps/zip.c fs/ramfs.c fs/ramfs_persist.c \
	    -o build/zip_test
	./build/zip_test

test-rtw:
	@mkdir -p build
	$(HOSTCC) -std=gnu11 -Wall -Wextra -Werror -O2 -DRTW8821CE_TEST -Ihal -Iarch/x86 \
	    tools/rtw8821ce_test.c arch/x86_64/rtw8821ce.c arch/x86_64/rtw8821ce_fw.c -o build/rtw8821ce_test
	./build/rtw8821ce_test

test-mem:
	@mkdir -p build
	$(HOSTCC) -std=gnu11 -Wall -Wextra -Werror -O2 -Ihal \
	    tools/hal_mem_test.c hal/hal_mem.c -o build/hal_mem_test
	./build/hal_mem_test

test-elf:
	@mkdir -p build
	$(HOSTCC) -std=gnu11 -Wall -Wextra -Werror -O2 -Ikernel \
	    tools/elf_test.c kernel/elf_loader.c -o build/elf_test
	./build/elf_test

test-api:
	@mkdir -p build
	$(HOSTCC) -std=gnu11 -Wall -Wextra -O2 -Iapps \
	    tools/app_api_test.c -o build/app_api_test
	./build/app_api_test

test-cc:
	@mkdir -p build
	$(HOSTCC) -std=gnu11 -Wall -Wextra -O2 -Ihal -Ifs -Iapps \
	    tools/poscc_test.c apps/poscc.c apps/app_runtime.c apps/hello.c apps/installer.c \
	    fs/ramfs.c fs/ramfs_persist.c hal/hal_mem.c hal/hal_blk_stub.c \
	    -o build/poscc_test
	./build/poscc_test

test-pkg:
	@mkdir -p build
	$(HOSTCC) -std=gnu11 -Wall -Wextra -O2 -Ihal -Ifs -Iapps \
	    tools/pkg_test.c apps/pkg.c apps/poscc.c apps/app_runtime.c apps/hello.c apps/installer.c \
	    fs/ramfs.c fs/ramfs_persist.c hal/hal_mem.c hal/hal_blk_stub.c \
	    -o build/pkg_test
	./build/pkg_test

test-tls:
	@mkdir -p build
	$(HOSTCC) -std=gnu11 -Wall -Wextra -O2 -Ihal -Ifs -Inet -Inet/ssh \
	    tools/tls_test.c net/tls.c net/ssh/sha2.c net/ssh/ed25519.c net/ssh/chachapoly.c \
	    -o build/tls_test
	./build/tls_test

test-sh:
	@mkdir -p build
	$(HOSTCC) -std=gnu11 -Wall -Wextra -O2 -Ihal -Ifs -Ishell \
	    tools/sh_test.c shell/sh.c fs/ramfs.c fs/ramfs_persist.c hal/hal_blk_stub.c \
	    -o build/sh_test
	./build/sh_test

test-buildsys:
	@mkdir -p build
	$(HOSTCC) -std=gnu11 -Wall -Wextra -O2 -Ihal -Ifs -Iapps \
	    tools/buildsys_test.c apps/buildsys.c apps/poscc.c apps/app_runtime.c apps/hello.c apps/installer.c \
	    fs/ramfs.c fs/ramfs_persist.c hal/hal_mem.c hal/hal_blk_stub.c \
	    -o build/buildsys_test
	./build/buildsys_test

pkg-server:
	python3 tools/pkg_server.py

# ============================================================================
clean:
	rm -rf build

help:
	@echo "proshivkaOS NEXT — цели сборки"
	@echo ""
	@echo "  make [ARCH=x86|x86_64|arm64] text   текстовый shell"
	@echo "  make [ARCH=x86|x86_64] gui          оконный интерфейс"
	@echo "  make [ARCH=...] touch               тач-интерфейс"
	@echo "  make [ARCH=...] run                 запустить текстовый профиль в QEMU"
	@echo "  make [ARCH=...] touch-run      запустить тач-интерфейс в QEMU"
	@echo "  make ARCH=arm64 image          сырой ARM64 Image для загрузчика"
	@echo "  make ARCH=arm64 touch-iso      загрузочный UEFI ISO тач-режима для qemu-arm64"
	@echo "  make ARCH=arm64 bootimg        Android boot.img для fastboot"
	@echo "  make mido                      образ для Redmi Note 4/4X одной командой"
	@echo "  make [ARCH=...] disk           создать образ диска disk.img (RamFS сохраняется на него)"
	@echo "  make [ARCH=...] disk-reset     стереть образ диска и создать заново"
	@echo "  make test-fs                   проверить сохранение RamFS на хосте"
	@echo "  make test-zip                  проверить zip/unzip на хосте"
	@echo "  make test-elf                  проверить ELF64 loader"
	@echo "  make ARCH=x86_64 user-test-elf собрать ELF-тест Ring 3 (elf run)"
	@echo "  make ARCH=x86_64 userland-libs  собрать системные static userland-библиотеки"
	@echo "  make test-userland-libs        проверить JSON/INI/WebSocket-библиотеки"
	@echo "  make userland-net-check       проверить сетевой API Userland"
	@echo "  make test-mem                  проверить kernel heap"
	@echo "  make musl-port-check           проверить syscall backend musl"
	@echo "  make musl-build                собрать статическую musl 1.2.6"
	@echo "  make musl-hello                собрать тестовый ELF с musl"
	@echo "  make musl-clean                удалить результаты сборки musl"
	@echo "  make cxxabi-build              собрать bootstrap C++ ABI"
	@echo "  make cxxabi-check              проверить статическую C++ ABI линковку"
	@echo "  make cxxabi-clean              удалить результаты C++ ABI"
	@echo "  make gcc-runtime-build         подготовить libsupc++ и libgcc"
	@echo "  make gcc-runtime-check         проверить RTTI и C++ исключения"
	@echo "  make gcc-runtime-clean         удалить результаты GCC runtime"
	@echo "  make libstdcxx-build           собрать libstdc++ из GCC 14.2.0 source"
	@echo "  make libstdcxx-check           проверить статическую линковку STL"
	@echo "  make libstdcxx-clean           удалить результаты libstdc++"
	@echo "  make toolchain-check           проверить конфигурацию musl-cross-make"
	@echo "  make toolchain-build           собрать GCC 14.2 cross toolchain через musl-cross-make"
	@echo "  make toolchain-install         установить libstdc++/libgcc в sysroot proshivkaOS"
	@echo "  make toolchain-clean           удалить сборку cross toolchain"
	@echo "  make clean                     удалить build/"
	@echo ""
	@echo "  Разрешение тач-сборки: make ARCH=arm64 touch SCREEN_W=720 SCREEN_H=1440"
	@echo "  Разрешение GUI:        make gui-run SCREEN_W=1440 SCREEN_H=900   (x86 и x86_64)"

# musl 1.2.6 port: compile backend, build static libc, and link a sample ELF.
musl-port-check:
	sh ./ports/musl/tests/check.sh

musl-build:
	sh ./ports/musl/build.sh

musl-hello: musl-build
	sh ./ports/musl/tests/build-hello.sh

musl-clean:
	rm -rf ports/musl/build-x86_64 ports/musl/install-x86_64 ports/musl/tests/hello-musl.elf

# Minimal Itanium C++ ABI bootstrap for static x86_64 programs.
cxxabi-build: musl-build
	sh ./ports/cxxabi/build.sh

cxxabi-check: musl-build
	sh ./ports/cxxabi/tests/check.sh

cxxabi-clean:
	rm -rf ports/cxxabi/build

# GCC C++ runtime bootstrap: libsupc++, DWARF unwinder, and compiler helpers.
gcc-runtime-build: musl-build cxxabi-build
	sh ./ports/gcc-runtime/build.sh

gcc-runtime-check: musl-build cxxabi-build gcc-runtime-build
	sh ./ports/gcc-runtime/tests/check.sh

gcc-runtime-clean:
	rm -rf ports/gcc-runtime/build

# GCC 14.2 libstdc++ source port. Requires GCC_SOURCE and a musl-targeting
# x86_64-linux-musl cross compiler; see ports/libstdcxx/README.md.
toolchain-check:
	sh ./ports/toolchain/check-config.sh

toolchain-build:
	sh ./ports/toolchain/build.sh

toolchain-install: toolchain-build musl-build
	sh ./ports/toolchain/install-runtime.sh

toolchain-clean:
	$(MAKE) -C ports/toolchain/musl-cross-make clean
	rm -rf ports/toolchain/musl-cross-make/output ports/toolchain/toolchain.path

libstdcxx-build: toolchain-build musl-build
	sh ./ports/libstdcxx/build.sh

libstdcxx-check: libstdcxx-build
	sh ./ports/libstdcxx/check.sh

libstdcxx-clean:
	rm -rf ports/libstdcxx/build-x86_64 ports/libstdcxx/libstdc++.a
