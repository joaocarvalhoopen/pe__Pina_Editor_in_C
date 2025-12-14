all:
	gcc -std=c11 -Wall -Wextra -O2 -D_XOPEN_SOURCE_EXTENDED	pina_editor.c -pthread $$(pkg-config --cflags --libs ncursesw) -o pe

all_old:
	gcc -std=c11 -Wall -Wextra -O2 -D_XOPEN_SOURCE_EXTENDED pina_editor.c -pthread $(pkg-config --cflags --libs ncursesw) -o pe

clean:
	rm -f pe

run:
	./pe

# pe is the editor.
