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

APP_TITLE       := Google Drive Sync
APP_AUTHOR      := Lacas0010
APP_VERSION     := 0.3.0

ARCH            := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

DEFINES         := -D__SWITCH__ -DAPP_VERSION_STR=\"$(APP_VERSION)\"

CFLAGS          := -g -Wall -O2 -ffunction-sections -fdata-sections \
                   $(ARCH) $(DEFINES)

CXXFLAGS        := $(CFLAGS) -std=gnu++20 -fno-rtti -fno-exceptions

ASFLAGS         := -g $(ARCH)

# Bibliotecas necessarias
LIBS            := -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz -lnx

PORTLIBS        ?= $(DEVKITPRO)/portlibs/switch
LIBDIRS         := $(PORTLIBS) $(LIBNX)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT   := $(CURDIR)/$(TARGET)
export TOPDIR   := $(CURDIR)

export VPATH    := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR  := $(CURDIR)/$(BUILD)

# Compila todos os modulos da arquitetura modular src/
CPPFILES        := ../src/main.cpp \
                   ../src/core/safety_guards.cpp \
                   ../src/core/sync_engine.cpp \
                   ../src/core/sync_intelligence.cpp \
                   ../src/network/curl_session.cpp \
                   ../src/network/drive_client.cpp \
                   ../src/network/oauth_manager.cpp \
                   ../src/network/resumable_upload.cpp \
                   ../src/network/updater.cpp \
                   ../src/storage/save_manager.cpp \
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
                   ../src/utils/log.cpp \
                   ../src/utils/time_util.cpp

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

$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp
	@if [ -f "$(TOPDIR)/icon.jpg" ]; then \
		elf2nro $< $@ --nacp=$(OUTPUT).nacp --icon=$(TOPDIR)/icon.jpg; \
	else \
		elf2nro $< $@ --nacp=$(OUTPUT).nacp; \
	fi
	@echo "NRO gerado com sucesso: $@"

$(OUTPUT).nacp:
	@nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

LDFLAGS         := -specs=$(DEVKITPRO)/libnx/switch.specs $(ARCH) -Wl,-Map,$(OUTPUT).map -Wl,--gc-sections

$(OUTPUT).elf: $(OFILES)
	@echo "Ligando $(notdir $@)..."
	@$(CXX) $(LDFLAGS) $(OFILES) $(LIBPATHS) $(LIBS) -o $@

main.o: $(TOPDIR)/../src/main.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

safety_guards.o: $(TOPDIR)/../src/core/safety_guards.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

sync_engine.o: $(TOPDIR)/../src/core/sync_engine.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

sync_intelligence.o: $(TOPDIR)/../src/core/sync_intelligence.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

curl_session.o: $(TOPDIR)/../src/network/curl_session.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

drive_client.o: $(TOPDIR)/../src/network/drive_client.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

oauth_manager.o: $(TOPDIR)/../src/network/oauth_manager.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

resumable_upload.o: $(TOPDIR)/../src/network/resumable_upload.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

updater.o: $(TOPDIR)/../src/network/updater.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

save_manager.o: $(TOPDIR)/../src/storage/save_manager.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

space_guard.o: $(TOPDIR)/../src/storage/space_guard.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

sync_manifest.o: $(TOPDIR)/../src/storage/sync_manifest.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

zip_util.o: $(TOPDIR)/../src/storage/zip_util.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

font_renderer.o: $(TOPDIR)/../src/ui/font_renderer.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

icons.o: $(TOPDIR)/../src/ui/icons.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

texture_cache.o: $(TOPDIR)/../src/ui/texture_cache.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

screen_main.o: $(TOPDIR)/../src/ui/screen_main.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

screen_select.o: $(TOPDIR)/../src/ui/screen_select.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

ui_manager.o: $(TOPDIR)/../src/ui/ui_manager.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

log.o: $(TOPDIR)/../src/utils/log.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

time_util.o: $(TOPDIR)/../src/utils/time_util.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

%.o: %.cpp
	@echo "Compilando $(notdir $<)..."
	@$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

-include $(DEPSDIR)/*.d

endif
