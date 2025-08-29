// re2c input.re -o input.inl --case-ranges -i

const char *
read_input(Key *key, char *chr, const char *in) 
{
  const char * YYMARKER, * YYCURSOR = in;
  *key = KEY_NONE;
  *chr = '\0';
  if (*YYCURSOR == '\0') 
    return YYCURSOR;
/*!re2c
    re2c:define:YYCTYPE = char;
    re2c:yyfill:enable  = 0;

    *            { *chr = *in            ; return YYCURSOR; }
    '\033\[\[A'  { *key = KEY_F1         ; return YYCURSOR; }
    '\033\[\[B'  { *key = KEY_F2         ; return YYCURSOR; }
    '\033\[\[C'  { *key = KEY_F3         ; return YYCURSOR; }
    '\033\[\[D'  { *key = KEY_F4         ; return YYCURSOR; }
    '\033\[\[E'  { *key = KEY_F5         ; return YYCURSOR; }
    '\033\[17~'  { *key = KEY_F6         ; return YYCURSOR; }
    '\033\[18~'  { *key = KEY_F7         ; return YYCURSOR; }
    '\033\[19~'  { *key = KEY_F8         ; return YYCURSOR; }
    '\033\[20~'  { *key = KEY_F9         ; return YYCURSOR; }
    '\033\[21~'  { *key = KEY_F10        ; return YYCURSOR; }
    '\033\[23~'  { *key = KEY_F11        ; return YYCURSOR; }
    '\033\[24~'  { *key = KEY_F12        ; return YYCURSOR; }
    '\033\[2~'   { *key = KEY_INSERT     ; return YYCURSOR; }
    '\033\[3~'   { *key = KEY_DELETE     ; return YYCURSOR; }
    '\033\[1~'   { *key = KEY_HOME       ; return YYCURSOR; }
    '\033\[4~'   { *key = KEY_END        ; return YYCURSOR; }
    '\033\[5~'   { *key = KEY_PGUP       ; return YYCURSOR; }
    '\033\[6~'   { *key = KEY_PGDN       ; return YYCURSOR; }
    '\033\[A'    { *key = KEY_ARROW_UP   ; return YYCURSOR; }
    '\033\[B'    { *key = KEY_ARROW_DOWN ; return YYCURSOR; }
    '\033\[D'    { *key = KEY_ARROW_LEFT ; return YYCURSOR; }
    '\033\[C'    { *key = KEY_ARROW_RIGHT; return YYCURSOR; }
*/
}

