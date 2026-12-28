# Sudoku, from Simplyph0/sonix-plus. Sources keep the src/gui/games/ paths they
# shared with the other games so the includes resolve inside the addon.
sudoku_CFLAGS = -I$(CURDIR)/sudoku -O3
sudoku_CXXFLAGS = $(sudoku_CFLAGS)
