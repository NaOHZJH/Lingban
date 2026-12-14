#include "frontend.hpp"
#include <charconv>
#include <chrono>
#include <iostream>
#include <iterator>
#include <set>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace
{
namespace fs = std::filesystem;
using namespace voice;

std::string read_input(std::istream& in)
{
    // One BOM plus at most four bytes per scalar. Read one extra to detect
    // overflow.
    std::string bytes(40004, '\0');
    in.read(bytes.data(), bytes.size());
    if (in.bad() || (in.fail() && !in.eof()))
        throw std::runtime_error("input read failed");
    if (in.gcount() == static_cast<std::streamsize>(bytes.size()))
        throw std::length_error("input exceeds 10000 code points");
    bytes.resize(in.gcount());
    return bytes;
}

struct Scratch
{
    fs::path dir;
    Scratch()
    {
        auto base = fs::temp_directory_path();
        auto id   = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 32; ++i)
        {
            dir = base / ("robot_voice_" + std::to_string(id + i));
            if (fs::create_directory(dir))
                return;
        }
        throw std::runtime_error("cannot reserve temporary directory");
    }
    ~Scratch()
    {
        std::error_code ec;
        fs::remove(dir / "sample.wav", ec);
        fs::remove(dir, ec);
    }
};

void selftest()
{
    Scratch temp;
    auto run = [&]()
    {
        auto path = temp.dir / "sample.wav";
        auto text = analyze("妈麻马骂");
        if (!text.warnings.empty())
            throw std::runtime_error("selftest: missing sample reading");
        write_wav(path, schedule(text.units));
        std::ifstream in(path, std::ios::binary);
        std::string data(std::istreambuf_iterator<char>{in}, {});
        auto le = [&](size_t index, int width)
        {
            uint32_t v = 0;
            for (int i = width - 1; i >= 0; --i)
                v = v * 256 + static_cast<unsigned char>(data.at(index + i));
            return v;
        };
        if (!in || data.size() != 44 + 31752 * 2 ||
            data.substr(0, 4) != "RIFF" || data.substr(8, 8) != "WAVEfmt " ||
            data.substr(36, 4) != "data" || le(4, 4) != data.size() - 8 ||
            le(16, 4) != 16 || le(20, 2) != 1 || le(22, 2) != 1 ||
            le(24, 4) != 44100 || le(28, 4) != 88200 || le(32, 2) != 2 ||
            le(34, 2) != 16 || le(40, 4) != data.size() - 44)
            throw std::runtime_error("selftest: invalid WAV");
        return data;
    };
    auto first = run();
    if (run() != first)
        throw std::runtime_error("selftest: non-reproducible output");
    std::cout << "Selftest OK (44100 Hz, 31752 samples, byte-identical)\n";
}

template <class T> T number(std::string_view input, const std::string& flag)
{
    T value{};
    auto end    = input.data() + input.size();
    auto result = std::from_chars(input.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end)
        throw std::invalid_argument("invalid " + flag);
    return value;
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
try
{
    auto arg = [&](int i)
    {
        auto str = fs::path(argv[i]).u8string();
        return std::string(str.begin(), str.end());
    };
    if (argc == 2 && arg(1) == "--selftest")
    {
        selftest();
        return 0;
    }
    if (argc == 2 && arg(1) == "--help")
    {
        std::cout << "robot_voice [--text-file FILE | --text ASCII] -o FILE "
                     "[--rate HZ] [--speed FACTOR]\n"
                  << "Reads UTF-8 from stdin by default. Use --selftest "
                     "separately.\n";
        return 0;
    }
    Options options;
    fs::path input, output;
    std::string bytes;
    std::set<std::string> flags;
    for (int i = 1; i < argc; ++i)
    {
        std::string flag = arg(i);
        if (!flags.insert(flag).second)
            throw std::invalid_argument("duplicate " + flag);
        if (++i == argc)
            throw std::invalid_argument("missing value or invalid flag: " +
                                        flag);
        if (flag == "--text-file")
            input = argv[i];
        else if (flag == "-o")
            output = argv[i];
        else if (flag == "--rate")
            options.rate = number<int>(arg(i), flag);
        else if (flag == "--speed")
            options.speed = number<double>(arg(i), flag);
        else if (flag == "--text")
        {
            bytes = arg(i);
            for (unsigned char c : bytes)
                if (c > 127)
                    throw std::invalid_argument("--text accepts ASCII only");
        }
        else
            throw std::invalid_argument("unknown option: " + flag);
    }
    options.validate();
    if (output.empty())
        throw std::invalid_argument("missing -o output.wav");
    if (flags.contains("--text-file"))
    {
        if (flags.contains("--text"))
            throw std::invalid_argument("conflicting input options");
        std::ifstream file(input, std::ios::binary);
        if (!file || !fs::is_regular_file(input))
            throw std::runtime_error("cannot read --text-file");
        if (fs::exists(output) && fs::equivalent(input, output))
            throw std::invalid_argument("same input and output file");
        bytes = read_input(file);
    }
    else if (!flags.contains("--text"))
    {
#ifdef _WIN32
        // Preserve CRLF and literal 0x1a when reading redirected UTF-8 with the
        // Windows CRT.
        if (_setmode(_fileno(stdin), _O_BINARY) == -1)
            throw std::runtime_error("cannot set stdin binary mode");
#endif
        bytes = read_input(std::cin);
    }
    auto text = analyze(bytes);
    for (const auto& warning : text.warnings)
        std::cerr << "warning: " << warning << '\n';
    write_wav(output, schedule(text.units, options));
    return 0;
}
catch (const std::exception& e)
{
    std::cerr << "robot_voice: " << e.what() << '\n';
    return 1;
}
