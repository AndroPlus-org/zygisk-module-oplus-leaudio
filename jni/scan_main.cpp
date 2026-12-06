// Offline checker: lea_scan <libbluetooth_jni.so> [patched-output]
// Lays the PT_LOAD segments out like the loader would, runs the signature search,
// prints what it found and optionally writes a patched copy of the file.
#include <elf.h>

#include <cstdio>
#include <cstring>
#include <vector>

#include "patcher.h"

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <lib.so> [out.so]\n", argv[0]);
        return 2;
    }
    FILE* f = fopen(argv[1], "rb");
    if (f == nullptr) {
        perror("open");
        return 1;
    }
    std::vector<uint8_t> file;
    uint8_t chunk[65536];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) file.insert(file.end(), chunk, chunk + n);
    fclose(f);

    const auto* eh = reinterpret_cast<const Elf64_Ehdr*>(file.data());
    const auto* ph = reinterpret_cast<const Elf64_Phdr*>(file.data() + eh->e_phoff);
    uint64_t image_size = 0;
    for (int i = 0; i < eh->e_phnum; ++i) {
        if (ph[i].p_type == PT_LOAD && ph[i].p_vaddr + ph[i].p_memsz > image_size) {
            image_size = ph[i].p_vaddr + ph[i].p_memsz;
        }
    }
    std::vector<uint8_t> image(image_size, 0);
    lea::Image img;
    img.base = image.data();
    struct Map { uint64_t vaddr, offset, filesz; };
    std::vector<Map> maps;
    for (int i = 0; i < eh->e_phnum; ++i) {
        if (ph[i].p_type != PT_LOAD) continue;
        memcpy(image.data() + ph[i].p_vaddr, file.data() + ph[i].p_offset, ph[i].p_filesz);
        img.segments.push_back({ph[i].p_vaddr, ph[i].p_filesz, (ph[i].p_flags & PF_X) != 0});
        maps.push_back({ph[i].p_vaddr, ph[i].p_offset, ph[i].p_filesz});
    }

    int found = 0;
    for (const lea::Patch& p : lea::FindAllPatches(img)) {
        const char* state = p.state == lea::State::Found ? "FOUND"
                          : p.state == lea::State::AlreadyPatched ? "ALREADY" : "NOTFOUND";
        printf("%-12s %-8s vaddr=0x%llx %s\n", p.name.c_str(), state,
               static_cast<unsigned long long>(p.vaddr), p.detail.c_str());
        for (size_t i = 0; i < p.replace.size(); ++i) {
            printf("    %08x -> %08x\n", p.expect[i], p.replace[i]);
        }
        if (p.state != lea::State::Found) continue;
        ++found;
        for (const Map& m : maps) {
            if (p.vaddr < m.vaddr || p.vaddr >= m.vaddr + m.filesz) continue;
            memcpy(file.data() + m.offset + (p.vaddr - m.vaddr), p.replace.data(),
                   p.replace.size() * 4);
        }
    }
    if (argc > 2) {
        FILE* o = fopen(argv[2], "wb");
        if (o == nullptr) {
            perror("out");
            return 1;
        }
        fwrite(file.data(), 1, file.size(), o);
        fclose(o);
        printf("wrote %s (%d patches)\n", argv[2], found);
    }
    return 0;
}
