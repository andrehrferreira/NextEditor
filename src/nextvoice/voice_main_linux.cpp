#if !defined(_WIN32)

#include <iostream>

int main() {
    std::cerr << "nextvoice: speech library (sherpa-onnx) is downloaded on demand when voice is enabled.\n";
    return 0;
}

#endif
