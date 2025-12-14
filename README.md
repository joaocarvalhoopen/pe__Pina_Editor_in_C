## pe - Pina Editor in C
A text editor for Linux that maybe can be used by a visually impaired person. Its in a very experimental stage.

## Description
A text editor for Linux that maybe can be used by a visually impaired person. (Its currently in a very experimental stage) <br>
This text editor uses the Open Source tts - Text To Speech espeak-ng .

## Screanshot

![./images/pina_editor.png](./images/pina_editor.png)

## Key bindings

```
Ctrl+Q Quit (twice if modified)
Ctrl+H Help (this screen)
Ctrl+P Speak cursor position (line/column)
Ctrl+D Speak word at cursor
Ctrl+O Open
Ctrl+S Save As
Ctrl+Z Undo
Ctrl+U Redo
Ctrl+E Speech on/off
Ctrl+T Toggle echo: last character / last word
Ctrl+Y Stop speech now
Ctrl+L Speak current line (punctuation expanded)
Ctrl+R Speak entire buffer (punctuation expanded)
Ctrl+G Top of file
Alt+J Bottom of file
F6 Bottom of file
Home or Ctrl+A Start of line
End  or Ctrl+N End of line
Ctrl+B Word back
Ctrl+F Word forward
Ctrl+K Selection start/end/clear
F2 Select all
Ctrl+W Copy selection (speaks copied text)
Ctrl+X Cut selection (speaks cut text)
Ctrl+V Paste
Ctrl+/ Find text
Ctrl+] Find next
Ctrl+\ Find previous

Esc to exit from search mode, open and save mode.
Arrow keys: move and speak character under cursor.
```

## How to compile and run

```

# Single source code file:
#     pina_editor.c

# This uses the Open Source tts - Text To Speach espeak-ng

# Linux ARCH or Omarchy:

    sudo pacman -S ncurses pkgconf espeak-ng

# Build ARCH and Omarchy:
    gcc -std=c11 -Wall -Wextra -O2 -D_XOPEN_SOURCE_EXTENDED  pina_editor.c -pthread $$(pkg-config --cflags --libs ncursesw) -o pe


# (Not tested)
# Ubuntu:

    sudo apt update
    sudo apt install build-essential pkg-config libncursesw5-dev espeak-ng

# (Not tested)
# Raspberry Pi:

    sudo apt update
    sudo apt install build-essential pkg-config libncursesw5-dev espeak-ng

# if espeak-ng is not available o Raspberry Pi use espeak

    sudo apt install espeak

# Build Ubuntu and  Raspberry Pi:
    gcc -std=c11 -Wall -Wextra -O2 -D_XOPEN_SOURCE_EXTENDED pina_editor.c -pthread $(pkg-config --cflags --libs ncursesw) -o pe


# Run:
./pe [-v voice] [file]
./pina_editor.exe [-v voice] [file]

```

## With the make

```
make clean
make
./pe
```

## License
MIT Open Source License

# Have fun
Best regards, <br>
Joao Carvalho
