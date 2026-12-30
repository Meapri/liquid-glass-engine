PREFIX ?= $(HOME)/.local

.PHONY: test install

test:
	python3 -B test_palette.py

# New file, then rename: a theme switch running right now never sees half a script
install: test
	install -Dm755 lumen_palette.py $(PREFIX)/bin/.lumen-palette.new
	mv -f $(PREFIX)/bin/.lumen-palette.new $(PREFIX)/bin/lumen-palette
