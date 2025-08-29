all: sfm.c
	gcc -static -Wall -O3 -o sfm sfm.c

musl: sfm.c
	musl-gcc -static -Wall -O3 -o sfm sfm.c

dbg: sfm.c
	gcc -static -Wall -O0 -g -o sfm sfm.c

fmt:
	astyle --style=gnu --pad-oper --pad-comma --pad-paren --align-pointer=name\
    --align-reference=name --pad-oper --unpad-paren --delete-empty-lines\
    --fill-empty-lines --break-one-line-headers --remove-braces\
    --break-return-type --min-conditional-indent=0 -n *.c

clean:
	rm -f *.o sfm
