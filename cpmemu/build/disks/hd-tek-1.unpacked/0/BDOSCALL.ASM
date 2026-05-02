; bdoscall.asm
PUBLIC _bdoscall
_bdoscall:
POP H
POP D
POP B
PUSH B
PUSH D
PUSH H
CALL 5
RET
