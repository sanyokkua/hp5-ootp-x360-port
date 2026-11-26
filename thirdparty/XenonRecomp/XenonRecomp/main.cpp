#include "pch.h"
#include "test_recompiler.h"

int main(int argc, char* argv[])
{
#ifndef XENON_RECOMP_CONFIG_FILE_PATH
    if (argc < 3)
    {
        printf("Usage: XenonRecomp [input TOML file path] [PPC context header file path]");
        return EXIT_SUCCESS;
    }
#endif

    const char* path = 
    #ifdef XENON_RECOMP_CONFIG_FILE_PATH
        XENON_RECOMP_CONFIG_FILE_PATH
    #else
        argv[1]
    #endif
        ;

    if (std::filesystem::is_regular_file(path))
    {
        Recompiler recompiler;
        if (!recompiler.LoadConfig(path))
            return -1;

        recompiler.Analyse();

        auto entry = recompiler.image.symbols.find(recompiler.image.entry_point);
        if (entry != recompiler.image.symbols.end())
        {
            entry->name = "_xstart";
        }

        const char* headerFilePath =
#ifdef XENON_RECOMP_HEADER_FILE_PATH
            XENON_RECOMP_HEADER_FILE_PATH
#else
            argv[2]
#endif
            ;

        recompiler.Recompile(headerFilePath);
        if (recompiler.fatalProblems != 0)
        {
            fmt::println("XenonRecomp: {} fatal problem(s), listed above as FATAL; the output has an #error for each", recompiler.fatalProblems);
            return EXIT_FAILURE;
        }
    }
    else
    {
        if (size_t problems = TestRecompiler::RecompileTests(path, argv[2]); problems != 0)
        {
            fmt::println("XenonRecomp: {} test function(s) not recompiled, listed above", problems);
            return EXIT_FAILURE;
        }
    }

    return EXIT_SUCCESS;
}
