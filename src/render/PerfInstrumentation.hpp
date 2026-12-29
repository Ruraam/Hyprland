#pragma once
#include <chrono>
#include <cstdint>
namespace APKarchyPerf {
struct SReadPixelsWindow { uint64_t calls=0,totalNs=0,maxNs=0,bytes=0; };
inline SReadPixelsWindow readPixelsWindow{};
inline void recordReadPixels(uint64_t ns,uint64_t bytes) { ++readPixelsWindow.calls; readPixelsWindow.totalNs+=ns; if(ns>readPixelsWindow.maxNs) readPixelsWindow.maxNs=ns; readPixelsWindow.bytes+=bytes; }
inline SReadPixelsWindow takeReadPixelsWindow() { auto result=readPixelsWindow; readPixelsWindow={}; return result; }
}
