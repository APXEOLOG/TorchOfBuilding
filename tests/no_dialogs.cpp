// Debug runs of the tests report failed asserts (nlohmann::json's, the STL's) on stderr and fail, instead of opening
// "Debug Assertion Failed" windows on the owner's screen (2026-11-08).
#if defined(_WIN32) && defined(_DEBUG)
#include <crtdbg.h>
#include <cstdlib>
#include <initializer_list>

namespace {
struct NoDialogs {
    NoDialogs() {
        for (int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
            _CrtSetReportMode(type, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
            _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
        }
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    }
} noDialogs;
} // namespace
#endif
