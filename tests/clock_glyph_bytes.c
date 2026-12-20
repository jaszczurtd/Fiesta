/* The display harness prints one 128 x 32 monochrome panel per hex line.
 * Decode each line separately for CMake's independent SHA-256 calculation. */
#include <stdio.h>
#include <string.h>

enum { IMAGE_BYTES = 128 * 32 / 8, GLYPHS = 2 * (0x80 - 0x20) };

int main(void) {
  for (int glyph = 0; glyph < GLYPHS; ++glyph) {
    char line[2 * IMAGE_BYTES + 2];
    unsigned char image[IMAGE_BYTES];
    if (!fgets(line, sizeof(line), stdin) ||
        strspn(line, "0123456789abcdefABCDEF") != 2 * IMAGE_BYTES ||
        line[2 * IMAGE_BYTES] != '\n') {
      fprintf(stderr, "Expected a complete panel at glyph %d\n", glyph);
      return 1;
    }
    for (size_t byte = 0; byte < sizeof(image); ++byte) {
      if (sscanf(line + 2 * byte, "%2hhx", &image[byte]) != 1)
        return 1;
    }
    char path[32];
    snprintf(path, sizeof(path), "glyph-%d.bin", glyph);
    FILE *file = fopen(path, "wb");
    if (!file) {
      perror(path);
      return 1;
    }
    size_t written = fwrite(image, 1, sizeof(image), file);
    if (fclose(file) != 0 || written != sizeof(image)) {
      fprintf(stderr, "Failed to write %s\n", path);
      return 1;
    }
  }
  if (fgetc(stdin) != EOF || ferror(stdin)) {
    fputs("Unexpected data after the final glyph\n", stderr);
    return 1;
  }
  return 0;
}
