
/** $VER: rcpmain.cpp (2026.12.30) P. Stuer **/

#include "pch.h"

#include "MIDIProcessor.h"
#include "RCP.h"

#include <format>
#include <print>          // C++23 std::print / std::println

using namespace rcp;

/// <summary>
/// 
/// </summary>
int rcpmain(int argc, wchar_t * argv[])
{
    int Result = 0;

    if (argc < 3)
    {
        std::println("Usage: rcpdump.exe [options] input.bin output.mid\n");
        std::println("Input file formats:\n");
        std::println("    RCP/R36/G36 Recomposer sequence file\n");
        std::println("    CM6         Recomposer MT-32/CM-64 control file\n");
        std::println("    GSD         Recomposer SC-55 control file\n");
        std::println("Output file formats:\n");
        std::println("    Sequence files are converted into MIDIs.\n");
        std::println("    Control files can be converted to raw SYX or MIDI.\n");
        std::println("        The file extension of the output file specifies the format.");
        std::println("\n");
        std::println("Options:\n");
        std::println("    -Loops n            Loop each track at least n times. (default: 2)\n");
        std::println("    -NoLoopExpansion    No Loop Extension. Do not fill short tracks to the length of longer ones.\n");
        std::println("    -WolfteamLoop       Wolfteam Loop mode (loop from measure 2 on)\n");
        std::println("    -KeepMutedChannels  Convert data with MIDI channel set to -1. Some RCPs use it for muting.\n");

        return 0;
    }

    converter_t RCPConverter;

    auto & Options = RCPConverter._Options;

    int argbase = 1;

    {
        while (argbase < argc && argv[argbase][0] == '-')
        {
            if (!::_wcsicmp(argv[argbase] + 1, L"Loops"))
            {
                argbase++;

                if (argbase < argc)
                {
                    Options.RCPLoopExpansion = (uint16_t) ::wcstoul(argv[argbase], nullptr, 0);

                    if (Options.RCPLoopExpansion == 0)
                        Options.RCPLoopExpansion = 2;
                }
            }
            else
            if (!::_wcsicmp(argv[argbase] + 1, L"NoLoopExpansion"))
                Options.ExpandLoops = true;
            else
            if (!::_wcsicmp(argv[argbase] + 1, L"WolfteamLoop"))
                Options.WolfteamLoopMode = true;
            else
            if (!::_wcsicmp(argv[argbase] + 1, L"KeepMutedChannels"))
                Options.KeepMutedChannels = true;
            else
                break;

            argbase++;
        }

        if (argc < argbase + 1)
        {
            std::println("Not enough arguments.\n");
            return 0;
        }
    }

    time_t Time;
	
    ::time(&Time);

    tm TM;

    ::localtime_s(&TM, &Time);

    char TimeText[32]; ::strftime(TimeText, _countof(TimeText), "%Y-%m-%d %H:%M:%S", &TM);

    const std::wstring FilePath(argv[argbase]);

    RCPConverter.SetFilePath(FilePath);

    std::println("\n{}, \"{}\"\n", TimeText, msc::WideToUTF8(FilePath));

    const auto ReadFile = [](const std::wstring & filePath) -> std::vector<uint8_t>
    {
        std::ifstream Stream(filePath, std::ios::binary | std::ios::ate);

        if (!Stream.is_open())
            throw std::runtime_error(std::format("Failed to open \"{}\" for reading)", msc::WideToUTF8(filePath)));

        const std::streamsize Size = Stream.tellg();

        Stream.seekg(0, std::ios::beg);

        std::vector<uint8_t> Data((size_t) Size);

        if (!Stream.read((char *) Data.data(), Size))
            throw std::runtime_error("Failed to read file.");

        return Data;
    };

    const auto WriteFile = [](const std::wstring & filePath, const std::vector<uint8_t> & buffer) -> void
    {
        std::ofstream Stream(filePath, std::ios::binary | std::ios::trunc);

        if (!Stream.is_open())
            throw std::runtime_error(std::format("Failed to open \"{}\" for writing.", msc::WideToUTF8(filePath)));

        if (!Stream.write((const char *) buffer.data(), (std::streamsize) buffer.size()))
            throw std::runtime_error("Failed to write file.");
    };

    try
    {
        auto SrcData = ReadFile(FilePath);

        std::vector<uint8_t> DstData;

        std::wstring FileExtension;

        if (argv[argbase + 1] != nullptr)
        {
            fs::path Path(argv[argbase + 1]);

            FileExtension = Path.extension().wstring();

            if (!FileExtension.empty() && FileExtension[0] == L'.')
                FileExtension = FileExtension.substr(1);
        }

        RCPConverter.ToSMF(SrcData, DstData, FileExtension);

        if (argc >= argbase + 2)
        {
            WriteFile(argv[argbase + 1], DstData);

            #ifdef _RCP_VERBOSE
            {
                std::println("Src: {} bytes, Dst: {} bytes\n", (int) SrcData.size(), (int) DstData.size());

                fs::path RefFilePath(FilePath);

                RefFilePath.replace_extension(L".mid");

                {
                    std::vector<uint8_t> RefData;

                    try
                    {
                        RefData = ReadFile(RefFilePath);
                    }
                    catch (std::runtime_error & e)
                    {
                        std::string Text(std::format("Reference file \"{}\" not found: ", msc::WideToUTF8(RefFilePath)));

                        throw std::runtime_error(Text + e.what());
                    }
    
                    if (RefData.size() != DstData.size())
                        throw std::runtime_error(std::format("Conversion error in \"{}\". File size mismatch (%u != %u)", msc::WideToUTF8(FilePath), RefData.size(), DstData.size()));

                    if (::memcmp(RefData.data(), DstData.data(), RefData.size()) != 0)
                        throw std::runtime_error(std::format("Conversion error in \"{}\". File content mismatch", msc::WideToUTF8(FilePath)));
                }

                midi::container_t Container;

                std::vector<uint8_t> Data;

                Data.insert(Data.end(), DstData.data(), DstData.data() + DstData.size());

                if (!midi::processor_t::Process(Data, FilePath.c_str(), Container))
                    throw std::runtime_error(std::format("MIDIProcesser failed: \"{}\"", msc::WideToUTF8(FilePath)));
            }
            #endif
        }
    }
    catch (std::exception & e)
    {
        std::println("Exception: {}\n", e.what());
    }

    ::putwchar('\n');

    return Result;
}
