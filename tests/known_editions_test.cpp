// Tests for the discs the installer knows by name but doesn't support
// (install/manifest.h KnownUnsupportedForXex): this game's build knows none,
// and its manifest takes the USA default.xex. Given installer.cpp (ctest
// passes it), it also checks that CheckGameVersion, the one check behind the
// installer screen, --install and --verify, asks before its generic message
// and logs the line.
#include <game/game_info.h>
#include <install/manifest.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

using namespace install;

namespace
{
    constexpr uint64_t kStandardSize = 4861952;
    constexpr std::string_view kStandardSha = "947f95c7306eabf5bc72972938df57a922798bafbc02edf1a9107f0462c721e1";

    bool Has(std::string_view text, std::string_view what)
    {
        return text.find(what) != std::string_view::npos;
    }

    void Table()
    {
        const KnownUnsupportedXex* standard = KnownUnsupportedForXex(kStandardSize, kStandardSha);
        CHECK(KnownUnsupportedXexes().empty(), "no unsupported edition known: %zu", KnownUnsupportedXexes().size());
        CHECK(standard == nullptr, "NFS: Carbon's standard edition means nothing here");
        // The supported disc: the USA default.xex (title 45410819).
        const ManifestFile& xex = GameManifest().Xex();
        CHECK(xex.sha256 == "9c59b114c4a7603050e0c7ae5d2a70965245ca8f50bb3814e330216f4fb88b00", "the USA default.xex");
        CHECK(GameManifest().titleId == 0x45410819, "title %08X", GameManifest().titleId);
        CHECK(!KnownUnsupportedForXex(xex.size, xex.sha256), "the supported disc is not known-unsupported");
    }

    // CheckGameVersion's body in installer.cpp.
    std::string CheckGameVersionBody(const std::string& path)
    {
        std::ifstream in(path, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        const std::string text = ss.str();
        size_t at = text.find("    Result CheckGameVersion(");
        size_t end = at == std::string::npos ? at : text.find("\n    }\n", at);
        return end == std::string::npos ? std::string() : text.substr(at, end - at);
    }

    void Installer(const std::string& path)
    {
        const std::string body = CheckGameVersionBody(path);
        CHECK(!body.empty(), "CheckGameVersion in %s", path.c_str());
        const size_t ask = body.find("KnownUnsupportedForXex(id.file->size, found)");
        const size_t title = body.find("if (id.titleId != manifest.titleId)");
        const size_t generic = body.find("but not a version this build supports");
        CHECK(ask != std::string::npos, "CheckGameVersion asks KnownUnsupportedForXex");
        CHECK(ask < title && ask < generic, "before the title check and the generic message");
        CHECK(Has(body, "fprintf(stderr, \"[install] %.*s recognised (not supported yet)\\n\""), "the log line");
        CHECK(Has(body, "return Fail(Error::UnsupportedVersion, std::string(known->message), id.file->path);"),
            "its message, as UnsupportedVersion");
    }
}

int main(int argc, char** argv)
{
    Table();
    if (argc > 1)
        Installer(argv[1]);
    else
        CHECK(false, "usage: known_editions_test <runtime/install/installer.cpp>");
    if (g_failures)
    {
        printf("%d failure(s)\n", g_failures);
        return 1;
    }
    printf("known_editions_test (%s): all checks passed\n", SB_GAME_NAME);
    return 0;
}
