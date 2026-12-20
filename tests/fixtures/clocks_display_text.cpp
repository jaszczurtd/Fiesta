#include <cstdarg>
#include <cstdio>
#include <hal/display/hal_display.h>

const char *err = "ERR";
int hal_display_prepare_text_v(char *text, size_t size, const char *format,
                               va_list args) {
  return vsnprintf(text, size, format, args);
}
int hal_display_prepare_text(char *text, size_t size, const char *format, ...) {
  va_list args;
  va_start(args, format);
  const int length = hal_display_prepare_text_v(text, size, format, args);
  va_end(args);
  return length;
}
