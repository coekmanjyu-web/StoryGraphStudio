#include "payload_format.hpp"
#include "storygraph/utf8_path.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <compressapi.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

int wmain(int argc, wchar_t** argv) {
    if (argc < 4) {
        std::cerr << "Usage: sg_pack <output.sgpak> <base_dir> <rel_file1> [rel_file2 ...]\n";
        return 1;
    }

    std::filesystem::path out_path(argv[1]);
    std::filesystem::path base_dir(argv[2]);

    std::vector<std::string> rel_paths;
    for (int i = 3; i < argc; ++i) {
        std::string utf8 = storygraph::wide_to_utf8(argv[i]);
        for (char& c : utf8) {
            if (c == '\\') c = '/';
        }
        rel_paths.push_back(std::move(utf8));
    }

    std::vector<uint8_t> raw;
    storygraph::installer::append_u32(raw, static_cast<uint32_t>(rel_paths.size()));

    for (const auto& rel : rel_paths) {
        std::filesystem::path src = base_dir / storygraph::path_from_utf8(rel);
        std::ifstream ifs(src, std::ios::binary | std::ios::ate);
        if (!ifs) {
            std::cerr << "Failed to open input file: " << storygraph::path_to_utf8(src) << "\n";
            return 2;
        }
        std::streamsize fsize = ifs.tellg();
        ifs.seekg(0, std::ios::beg);
        std::vector<uint8_t> bytes(static_cast<size_t>(fsize));
        if (fsize > 0 && !ifs.read(reinterpret_cast<char*>(bytes.data()), fsize)) {
            std::cerr << "Failed to read input file: " << storygraph::path_to_utf8(src) << "\n";
            return 3;
        }

        storygraph::installer::append_u32(raw, static_cast<uint32_t>(rel.size()));
        raw.insert(raw.end(), rel.begin(), rel.end());
        storygraph::installer::append_u64(raw, static_cast<uint64_t>(bytes.size()));
        raw.insert(raw.end(), bytes.begin(), bytes.end());
    }

    COMPRESSOR_HANDLE comp = nullptr;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &comp)) {
        std::cerr << "CreateCompressor failed: " << GetLastError() << "\n";
        return 4;
    }

    SIZE_T comp_size = 0;
    Compress(comp, raw.data(), raw.size(), nullptr, 0, &comp_size);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || comp_size == 0) {
        std::cerr << "Compress size query failed: " << GetLastError() << "\n";
        CloseCompressor(comp);
        return 5;
    }

    std::vector<uint8_t> compressed(comp_size);
    SIZE_T actual_size = 0;
    if (!Compress(comp, raw.data(), raw.size(), compressed.data(), compressed.size(), &actual_size)) {
        std::cerr << "Compress failed: " << GetLastError() << "\n";
        CloseCompressor(comp);
        return 6;
    }
    CloseCompressor(comp);

    std::error_code ec;
    std::filesystem::create_directories(out_path.parent_path(), ec);
    std::ofstream ofs(out_path, std::ios::binary);
    if (!ofs) {
        std::cerr << "Failed to open output payload: " << storygraph::path_to_utf8(out_path) << "\n";
        return 7;
    }

    std::vector<uint8_t> header;
    header.insert(header.end(), std::begin(storygraph::installer::kPayloadMagic), std::end(storygraph::installer::kPayloadMagic));
    storygraph::installer::append_u64(header, static_cast<uint64_t>(raw.size()));

    ofs.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    ofs.write(reinterpret_cast<const char*>(compressed.data()), static_cast<std::streamsize>(actual_size));
    if (!ofs.good()) {
        std::cerr << "Failed while writing output payload.\n";
        return 8;
    }

    std::cout << "[sg_pack] Packed " << rel_paths.size() << " files ("
              << raw.size() << " -> " << actual_size << " bytes LZMS)\n";
    return 0;
}
