#pragma once
// Keeps a function, lambda or block out of its caller: MSVC's optimizer is superlinear in a function's size, so a
// function that inlines too much takes minutes to compile in Release (CLAUDE.md, "Compile time").
#if defined(_MSC_VER)
#define TOB_NOINLINE __declspec(noinline)
#else
#define TOB_NOINLINE __attribute__((noinline))
#endif
