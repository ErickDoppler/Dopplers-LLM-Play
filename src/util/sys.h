// Small Windows helpers: UTF-8 paths, files, hashing, processes.
#pragma once
#include <winsock2.h>
#include <windows.h>
#include <string>
#include <vector>

namespace sys {
std::wstring widen(const std::string& s);
std::string narrow(const std::wstring& s);
std::string exeDir();                        // folder holding the exe, no trailing slash
std::string dataDir();                       // <exe>\DATA
std::string modelDir();                      // <exe>\MODEL
std::string outputDir();                     // <exe>\OUTPUT
std::string join(const std::string& a, const std::string& b);
std::string fileName(const std::string& p);
std::string lower(std::string s);
std::string trim(const std::string& s);
bool exists(const std::string& p);
bool isDir(const std::string& p);
bool makeDirs(const std::string& p);
bool readFile(const std::string& p, std::string& out);
bool writeFile(const std::string& p, const std::string& data);   // writes <p>.tmp, then replaces p
bool removeFile(const std::string& p);
void removeTree(const std::string& dir);     // only for folders the app created itself
unsigned long long fileSize(const std::string& p);
void listFiles(const std::string& root, std::vector<std::string>& out, int maxDepth);  // relative, '/' separated
std::string timestamp();                     // yyyymmdd-hhmmss
double now();                                // seconds, monotonic
unsigned long long epoch();                  // seconds since 1970
std::string humanSize(unsigned long long n);
std::string randomHex(int bytes);
std::string base64(const std::string& data);
// CreateProcessW for a program that gets only the standard handles named in si (STARTF_USESTDHANDLES) and not every
// handle that is open and inheritable at that moment, such as a file another thread is just writing: the program
// would keep that open for as long as it runs.
BOOL startProcess(const wchar_t* exe, wchar_t* commandLine, DWORD flags, void* environment, const wchar_t* directory,
                  STARTUPINFOW* si, PROCESS_INFORMATION* pi);
// Runs a program hidden, collects stdout and stderr. false if it cannot start or times out.
bool runCapture(const std::string& exe, const std::string& args, const std::string& cwd, std::string& out,
                unsigned long& exitCode, unsigned long timeoutMs = 120000);
void log(const std::string& line);           // appends to DATA\logs\app.log
bool validUtf8(const std::string& s);
std::string toUtf8(const std::string& s);    // replaces bytes that are not UTF-8
bool unzip(const std::string& zip, const std::string& dest, std::string& err);   // with the tar.exe of Windows
}
