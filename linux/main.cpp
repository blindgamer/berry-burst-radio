// Berry Burst Radio for Linux — entry point. "berry-burst-radio --selftest [--no-audio]" checks the whole core
// without a window and writes "Berry Burst Radio self-test.txt" in the data folder.
#include <cstdio>
#include <cstring>
#include <fstream>

#include "platform.h"
#include "selftest.h"
#include "ui.h"

static int runSelfTestMode(bool withAudio) {
  wd::platformInitNetworking();
  std::string dir = wd::platformAppDataDir();
  wd::makeDirs(dir);
  wd::setLogPath(wd::pathJoin(dir, std::string(wd::kAppName) + " self-test.log"));
  printf("%s %s self-test. This takes about a minute.\n", wd::kAppName, wd::kAppVersion);
  fflush(stdout);
  bool ok = false;
  std::string report = wd::runSelfTest(
      [](const std::string& l) {
        printf("%s\n", l.c_str());
        fflush(stdout);
      },
      ok, withAudio);
  std::string path = wd::pathJoin(dir, std::string(wd::kAppName) + " self-test.txt");
  std::ofstream f(path, std::ios::binary);
  f << report;
  bool saved = (bool)f;
  printf("%s\n", ok ? "Result: everything works." : "Result: some checks failed. Please send the report to the developer.");
  printf("%s\n", saved ? ("Report saved to " + path).c_str() : "The report could not be saved.");
  return ok ? 0 : 1;
}

int main(int argc, char** argv) {
  bool selftest = false, noAudio = false;
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "--selftest")) selftest = true;
    else if (!strcmp(argv[i], "--no-audio")) noAudio = true;
    else if (!strcmp(argv[i], "--version")) {
      printf("%s %s\n", wd::kAppName, wd::kAppVersion);
      return 0;
    }
  }
  if (selftest) return runSelfTestMode(!noAudio);
  std::string dir = wd::platformAppDataDir();
  wd::setLogPath(wd::pathJoin(dir, std::string(wd::kAppName) + ".log"));
  wdl::App app;
  return app.run(argc, argv);
}
