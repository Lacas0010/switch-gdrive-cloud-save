#---------------------------------------------------------------------------------
# Makefile raiz — Google Drive Cloud Save Suite (gdrive-sync .NRO)
# Delega a compilacao integral para gui/Makefile (arquitetura modular src/).
#---------------------------------------------------------------------------------

.PHONY: all gui-app dist clean

all: gui-app

gui-app:
	@echo "--- Compilando Aplicativo GUI (.NRO) ---"
	@$(MAKE) --no-print-directory -C gui -f Makefile

dist: gui-app
	@echo "Montando estrutura completa para o Cartao SD..."
	@mkdir -p dist/switch/gdrive-sync
	@cp gui/gdrive-sync.nro dist/switch/gdrive-sync/gdrive-sync.nro
	@mkdir -p dist/config/gdrive-sync/temp
	@cp config.example.json dist/config/gdrive-sync/config.example.json
	@if [ -f "custom_titles.json" ]; then cp custom_titles.json dist/config/gdrive-sync/custom_titles.json; fi
	@if [ -f "data/titledb_cache.json" ]; then cp data/titledb_cache.json dist/config/gdrive-sync/titledb_cache.json; fi
	@echo "=========================================================="
	@echo " Pacote gerado com sucesso em ./dist/ :"
	@echo "   - dist/switch/gdrive-sync/gdrive-sync.nro"
	@echo "   - dist/config/gdrive-sync/"
	@echo "=========================================================="

clean:
	@echo Limpando build e pacotes...
	@rm -rf dist
	@$(MAKE) --no-print-directory -C gui clean
