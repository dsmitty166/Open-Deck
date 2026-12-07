#pragma once
// JPEG pictures of the cameras -> RGB565, scaled while decoding (jpeg.cpp)
#include <stdint.h>
#include <stddef.h>

struct JpegPicture {
  // in
  const uint8_t* jpg;
  size_t len;
  int    maxW, maxH;      // the result fits into this size, with the right proportions on the glass
  bool   (*alive)();      // false: nobody wants the picture any more, give up
  // out
  uint16_t* px;           // w x h pixels in PSRAM, owned by the caller
  int    w, h;
  int    srcW, srcH;
  bool   fast;            // which decoder was used
  char   msg[48];         // why it failed
  // kept from picture to picture (start with 0)
  uint8_t refused;        // how often in a row the fast decoder failed
  int    halfFor;         // memory was too short for pictures of this width: half the size
};
bool jpeg_decode(JpegPicture& p);
