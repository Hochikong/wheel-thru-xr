// PSP Desk Portal - tiny file logger shared by the OpenXR layer and psp_testapp.
#pragma once
#include <cstdarg>
#include <string>

namespace psp {

// Configure the log file (call once, early). The file is opened lazily on the first log line.
// Log directory resolution order:
//   1. explicitLogDir (if non-empty)
//   2. %PSP_LOG_DIR% environment variable (if set)
//   3. %LOCALAPPDATA%\PSPDeskPortal\logs
void log_init(const wchar_t* fileName, const wchar_t* explicitLogDir = nullptr);

// Append one timestamped line. Thread-safe. Never throws.
void log_printf(const char* fmt, ...);
void log_vprintf(const char* fmt, va_list ap);

// Full path of the active log file ("" if logging could not be initialised).
std::wstring log_file_path();

}  // namespace psp
