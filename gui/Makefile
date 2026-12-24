#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Por favor, defina a variavel de ambiente DEVKITPRO")
endif

include $(DEVKITPRO)/libnx/switch_rules

#---------------------------------------------------------------------------------
# Configuracoes da Aplicacao GUI (.NRO)
#---------------------------------------------------------------------------------
TARGET          := gdrive-sync
BUILD           := build
SOURCES         := ../src ../src/core ../src/network ../src/storage ../src/ui ../src/utils
INCLUDES        := include ../src ../src/core ../src/network ../src/storage ../src/ui ../src/utils
ROMFS           := romfs

APP_TITLE       := Google Drive Sync
APP_AUTHOR      := Lacas0010
APP_VERSION     := 0.5.0

DEBUG           ?= 0
ifeq ($(DEBUG),1)
DEBUG_CFLAGS    := -g
STRIP_LDFLAGS   := -Wl,-Map,$(OUTPUT).map -Wl,--gc-sections
else
DEBUG_CFLAGS    :=
STRIP_LDFLAGS   := -Wl,--gc-sections,-s
endif

ARCH            := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

DEFINES         := -D__SWITCH__ -DAPP_VERSION_STR=\"$(APP_VERSION)\"

CFLAGS          := $(DEBUG_CFLAGS) -Wall -Wextra -O2 -ffunction-sections -fdata-sections \
                   $(ARCH) $(DEFINES)

CXXFLAGS        := $(CFLAGS) -std=gnu++20 -fno-rtti -fno-exceptions

ASFLAGS         := $(DEBUG_CFLAGS) $(ARCH)

# Bibliotecas necessarias
LIBS            := -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz -lnx

PORTLIBS        ?= $(DEVKITPRO)/portlibs/switch
LIBDIRS         := $(PORTLIBS) $(LIBNX)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT   := $(CURDIR)/$(TARGET)
export TOPDIR   := $(CURDIR)
export DEBUG

export VPATH    := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR  := $(CURDIR)/$(BUILD)

# Compila todos os modulos da arquitetura modular src/
CPPFILES        := ../src/main.cpp \
                   ../src/core/safety_guards.cpp \
                   ../src/core/sync_engine.cpp \
                   ../src/core/sync_intelligence.cpp \
                   ../src/network/curl_session.cpp \
                   ../src/network/drive_client.cpp \
                   ../src/network/http_transport.cpp \
                   ../src/network/oauth_manager.cpp \
                   ../src/network/resumable_upload.cpp \
                   ../src/network/updater.cpp \
                   ../src/storage/save_fs.cpp \
                   ../src/storage/save_manager.cpp \
                   ../src/storage/sha256.cpp \
                   ../src/storage/space_guard.cpp \
                   ../src/storage/sync_manifest.cpp \
                   ../src/storage/zip_util.cpp \
                   ../src/ui/font_renderer.cpp \
                   ../src/ui/icons.cpp \
                   ../src/ui/texture_cache.cpp \
                   ../src/ui/screen_main.cpp \
                   ../src/ui/screen_select.cpp \
                   ../src/ui/screen_restore.cpp \
                   ../src/ui/ui_manager.cpp \
                   ../src/utils/atomic_file.cpp \
                   ../src/utils/json.cpp \
                   ../src/utils/log.cpp \
                   ../src/utils/time_util.cpp \
                   ../src/utils/title_resolver.cpp

export OFILES   := $(notdir $(CPPFILES:.cpp=.o))

export INCLUDE  := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                   $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                   -I$(CURDIR)/$(BUILD)

export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

.PHONY: $(BUILD) clean all

all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo Limpando aplicacao GUI...
	@rm -rf $(BUILD) $(TARGET).elf $(TARGET).nro $(TARGET).nacp

else

#---------------------------------------------------------------------------------
# Regras de compilacao internas
#---------------------------------------------------------------------------------
.PHONY: all

all: $(OUTPUT).nro

$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp $(TOPDIR)/$(ROMFS)/cacert.pem
	@if [ -f "$(TOPDIR)/icon.jpg" ]; then \
		elf2nro $(OUTPUT).elf $@ --nacp=$(OUTPUT).nacp --icon=$(TOPDIR)/icon.jpg --romfsdir=$(TOPDIR)/$(ROMFS); \
	else \
		elf2nro $(OUTPUT).elf $@ --nacp=$(OUTPUT).nacp --romfsdir=$(TOPDIR)/$(ROMFS); \
	fi
	@echo "NRO gerado com sucesso (com romfs:/cacert.pem): $@"

$(OUTPUT).nacp:
	@nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

LDFLAGS         := -specs=$(DEVKITPRO)/libnx/switch.specs $(ARCH) $(STRIP_LDFLAGS)

$(OUTPUT).elf: $(OFILES)
	@echo "Ligando $(notdir $@)..."
	@$(CXX) $(LDFLAGS) $(OFILES) $(LIBPATHS) $(LIBS) -o $@

%.o: %.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

-include $(DEPSDIR)/*.d

endif
