#pragma once

#include "kernels.h"

namespace irodori::avx512 {

void pack(const Source & w, Format format, Packed & p);
void conv1d(const float * x, int64_t t, const Packed & w, const float * bias, int64_t dilation, float * y);
void conv_transpose(const float * x, int64_t t, const Packed & w, const float * bias, int64_t stride, float * y);

}  // namespace irodori::avx512
