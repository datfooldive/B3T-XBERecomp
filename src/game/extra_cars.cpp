#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

X86_EXTERN_FUNC(__imp__sub_0002DDF0);
X86_EXTERN_FUNC(__imp__sub_000BCEF0);
X86_EXTERN_FUNC(__imp__sub_000BDF10);
X86_EXTERN_FUNC(__imp__sub_000BE250);
X86_EXTERN_FUNC(__imp__sub_000C07E0);
X86_EXTERN_FUNC(__imp__sub_001571C0);
X86_EXTERN_FUNC(__imp__sub_001572C0);
X86_EXTERN_FUNC(__imp__sub_00157300);
X86_EXTERN_FUNC(__imp__sub_00157440);
X86_EXTERN_FUNC(__imp__sub_001574A0);
X86_EXTERN_FUNC(__imp__sub_00158A60);
X86_EXTERN_FUNC(__imp__sub_001AECC0);

namespace {

using ::kernel::R32;
using ::kernel::W32;

constexpr char kMagic[] = "B3TCARS1";
constexpr size_t kFolderName = 4;
constexpr std::string_view kTallFolder = "UMA_";
constexpr uint32_t kTextBytes = 64;
constexpr uint32_t kTextureBytes = 0x24C0;
constexpr uint32_t kTextureStride = 0x2500;
constexpr uint32_t kTexturePalette = 0x2080;
constexpr uint32_t kMaxCars = 99;
constexpr uint32_t kMaxPerPage = 20;

constexpr uint32_t kFirstClass = 10;
constexpr uint32_t kAnyClass = 9;

constexpr uint32_t kCarList = 0x004D2000;
constexpr uint32_t kCarListCapacity = 128;
constexpr uint32_t kCarListIds = 0x408;
constexpr std::array<uint32_t, 3> kCarListValues = {0x008, 0x208, 0xA08};
constexpr uint32_t kMenuCarIds = 0x0039FC90;
constexpr uint32_t kMenuCarNames = 0x0039FFB8;
constexpr uint32_t kTextTable = 0x004D532C;

constexpr uint32_t kMenuEntries = 0x0C;
constexpr uint32_t kMenuLeavingEntries = 0xFC;
constexpr uint32_t kMenuEntryBytes = 12;
constexpr uint32_t kMenuCount = 0x248;
constexpr uint32_t kMenuLeavingCount = 0x24C;
constexpr uint32_t kMenuMoving = 0x238;
constexpr uint32_t kMenuLastClass = 0x254;
constexpr uint32_t kMenuClass = 0x258;
constexpr uint32_t kMenuFilter = 0x25C;
constexpr uint32_t kMenuAllClasses = 0x264;
constexpr uint32_t kMenuAllCars = 0x265;

constexpr uint32_t kPlayers = 0x0073F190;
constexpr uint32_t kPlayerBytes = 0x2470;
constexpr uint32_t kPlayerCarId = 0x1970;
constexpr uint32_t kViewTargetHeight = 0x74;
constexpr uint32_t kViewHeight = 0x80;
constexpr uint32_t kViewDistance = 0x84;
constexpr uint32_t kViewPlayer = 0xAC;
constexpr float kViewRaise = 0.6f;
constexpr float kViewZoomOut = 1.07f;

struct Pack {
    std::string prefix;
    uint32_t first = 0;
    uint32_t count = 0;
    bool tall = false;
};

using Title = std::array<char16_t, kTextBytes / 2>;

struct Category {
    Title title{};
    uint32_t first = 0;
    uint32_t count = 0;
    uint32_t per_page = 0;
};

struct Page {
    uint32_t first = 0;
    uint32_t count = 0;
    Title title{};
};

struct Cars {
    uint32_t count = 0;
    std::vector<Pack> packs;
    std::vector<Category> categories;
    std::vector<Page> pages;
    std::vector<uint64_t> ids;
    std::vector<char> names;
    std::vector<uint8_t> textures;
    uint32_t texture_va = 0;
    bool texture_failed = false;
    uint32_t name_text = 0;
    uint32_t name_pointers = 0;
    uint32_t name_indices = 0;
    uint32_t page_pointers = 0;
};

uint64_t EncodeId(std::string text) {
    constexpr std::string_view kAlphabet = " -/0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_";
    text.resize(12, ' ');
    uint64_t id = 0;
    for (char c : text) id = id * kAlphabet.size() + kAlphabet.find(c);
    return id;
}

std::filesystem::path CarsDir() { return app::ExeDir() / "mods" / "pveh"; }

// the folder's name starts the ids of its cars, which have room for four characters
std::vector<std::string> PackFolders() {
    std::vector<std::string> names;
    std::error_code error;
    for (std::filesystem::directory_iterator it(CarsDir(), error), end; !error && it != end; it.increment(error)) {
        const std::string name = it->path().filename().string();
        const bool fits = name.size() == kFolderName && name.back() == '_' &&
                          std::all_of(name.begin(), name.end(), [](char c) {
                              return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
                          });
        std::error_code missing;
        if (fits && std::filesystem::is_regular_file(it->path() / "cars.bin", missing)) names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

struct Header {
    char magic[8];
    uint32_t count;
    uint32_t per_page;
    Title category;
};
static_assert(sizeof(Header) == 16 + kTextBytes);

bool ReadHeader(std::ifstream& file, Header& head) {
    if (!file.read(reinterpret_cast<char*>(&head), sizeof(head)) || std::memcmp(head.magic, kMagic, sizeof(head.magic))) return false;
    head.category.back() = 0;
    std::fill(std::find(head.category.begin(), head.category.end(), u'\0'), head.category.end(), u'\0');
    return head.count && head.count <= kMaxCars && head.per_page && head.per_page <= kMaxPerPage;
}

// folders with the same category share its pages, so their cars have to follow each other
std::vector<std::string> GroupedFolders() {
    std::vector<std::pair<Title, std::vector<std::string>>> groups;
    for (const std::string& name : PackFolders()) {
        std::ifstream file(CarsDir() / name / "cars.bin", std::ios::binary);
        Header head;
        if (!ReadHeader(file, head)) continue;
        auto group = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == head.category; });
        if (group == groups.end()) group = groups.insert(groups.end(), {head.category, {}});
        group->second.push_back(name);
    }
    std::vector<std::string> names;
    for (const auto& group : groups) names.insert(names.end(), group.second.begin(), group.second.end());
    return names;
}

void LoadPack(Cars& cars, std::string_view name) {
    const std::filesystem::path folder = CarsDir() / name;
    std::ifstream file(folder / "cars.bin", std::ios::binary);
    Header head;
    if (!ReadHeader(file, head)) return;
    const uint32_t count = head.count;

    for (uint32_t i = 1; i <= count; ++i) {
        for (const char* type : {".bgv", ".hwd", ".lwd"}) {
            const std::filesystem::path path = folder / ("Car" + std::to_string(i) + type);
            std::error_code error;
            if (std::filesystem::is_regular_file(path, error)) continue;
            LOGR("mods: the cars in %s are off, %s is missing", std::string(name).c_str(), path.filename().string().c_str());
            return;
        }
    }

    std::vector<char> names(size_t(count) * kTextBytes);
    std::vector<uint8_t> textures(size_t(count) * kTextureBytes);
    for (uint32_t i = 0; i < count; ++i) {
        if (!file.read(&names[size_t(i) * kTextBytes], kTextBytes) ||
            !file.read(reinterpret_cast<char*>(&textures[size_t(i) * kTextureBytes]), kTextureBytes))
            return;
    }

    const Pack pack{std::string(name) + "CAR", cars.count, count, name == kTallFolder};
    for (uint32_t i = 1; i <= count; ++i) cars.ids.push_back(EncodeId(pack.prefix + std::to_string(i)));
    cars.names.insert(cars.names.end(), names.begin(), names.end());
    cars.textures.insert(cars.textures.end(), textures.begin(), textures.end());
    if (cars.categories.empty() || cars.categories.back().title != head.category)
        cars.categories.push_back({head.category, cars.count, 0, head.per_page});
    cars.categories.back().count += count;
    cars.packs.push_back(pack);
    cars.count += count;
    LOGR("mods: %u extra cars from %s", count, std::string(name).c_str());
}

void AddPages(Cars& cars, const Category& category) {
    const uint32_t pages = (category.count + category.per_page - 1) / category.per_page;
    for (uint32_t i = 0; i < pages; ++i) {
        const uint32_t before = i * category.per_page;
        Page page{category.first + before, std::min(category.per_page, category.count - before), category.title};
        if (pages > 1) {
            size_t end = 0;
            while (end < page.title.size() - 5 && page.title[end]) ++end;
            page.title[end++] = u' ';
            if (i >= 9) page.title[end++] = char16_t(u'0' + (i + 1) / 10);
            page.title[end++] = char16_t(u'0' + (i + 1) % 10);
            page.title[end] = 0;
        }
        cars.pages.push_back(page);
    }
}

std::unique_ptr<Cars> Load(uint8_t* base) {
    auto cars = std::make_unique<Cars>();
    for (const std::string& folder : GroupedFolders()) LoadPack(*cars, folder);
    for (const Category& category : cars->categories) AddPages(*cars, category);
    if (!cars->count) return nullptr;

    const uint32_t pages = uint32_t(cars->pages.size());
    const uint32_t pointer_bytes = (cars->count * 2 + pages) * 4;
    cars->name_pointers = ::mem::AllocSystem(pointer_bytes + (cars->count + pages) * kTextBytes);
    if (!cars->name_pointers) return nullptr;
    cars->name_indices = cars->name_pointers + cars->count * 4;
    cars->page_pointers = cars->name_indices + cars->count * 4;
    cars->name_text = cars->name_pointers + pointer_bytes;
    for (uint32_t i = 0; i < cars->count; ++i) {
        const uint32_t text = cars->name_text + i * kTextBytes;
        std::memcpy(base + text, &cars->names[size_t(i) * kTextBytes], kTextBytes - 2);
        std::memset(base + text + kTextBytes - 2, 0, 2);
        W32(cars->name_pointers + i * 4, text);
    }
    for (uint32_t i = 0; i < pages; ++i) {
        const uint32_t text = cars->name_text + (cars->count + i) * kTextBytes;
        std::memcpy(base + text, cars->pages[i].title.data(), kTextBytes);
        W32(cars->page_pointers + i * 4, text);
    }
    return cars;
}

Cars* Extra(uint8_t* base) {
    static const std::unique_ptr<Cars> cars = Load(base);
    return ::kernel::g_use_mods ? cars.get() : nullptr;
}

int32_t IndexOf(const Cars* cars, uint32_t lo, uint32_t hi) {
    if (!cars) return -1;
    const uint64_t id = uint64_t(hi) << 32 | lo;
    for (uint32_t i = 0; i < cars->count; ++i)
        if (cars->ids[i] == id) return int32_t(i);
    return -1;
}

int32_t IdArgument(uint8_t* base, uint32_t esp) { return IndexOf(Extra(base), R32(esp + 4), R32(esp + 8)); }

uint32_t PageOf(const Cars& cars, uint32_t index) {
    uint32_t page = 0;
    while (index >= cars.pages[page].first + cars.pages[page].count) ++page;
    return page;
}

bool IsTall(const Cars* cars, int32_t index) {
    if (index < 0) return false;
    for (const Pack& pack : cars->packs)
        if (uint32_t(index) - pack.first < pack.count) return pack.tall;
    return false;
}

uint32_t TextIndex(uint32_t pointer) { return (pointer - R32(R32(kTextTable) + 0x0C)) >> 2; }

uint32_t Texture(Cars& cars, uint8_t* base, uint32_t index) {
    if (!cars.texture_va && !cars.texture_failed) {
        cars.texture_va = ::mem::AllocContiguous(cars.count * kTextureStride, 0, 0xFFFFFFFF, 0x1000);
        cars.texture_failed = !cars.texture_va;
        LOGR("mods: car previews %s", cars.texture_failed ? "do not fit in memory" : "loaded");
        for (uint32_t i = 0; i < cars.count && cars.texture_va; ++i) {
            const uint32_t va = cars.texture_va + i * kTextureStride;
            const uint32_t palette = va + kTexturePalette;
            std::memcpy(base + va, &cars.textures[size_t(i) * kTextureBytes], kTextureBytes);
            W32(va + 0x04, (va + R32(va + 0x04)) & 0x0FFFFFFF);
            W32(va + 0x14, palette);
            W32(palette + 0x04, (va + R32(palette + 0x04)) & 0x0FFFFFFF);
        }
    }
    return cars.texture_va ? cars.texture_va + index * kTextureStride : 0;
}

uint32_t LastGameClass(const uint8_t* base, uint32_t menu) {
    if (!base[menu + kMenuAllCars]) return 4;
    return base[menu + kMenuAllClasses] ? 6 : 5;
}

void Unlock(uint8_t* base, uint32_t entries, uint32_t count) {
    for (uint32_t i = 0; i < std::min(count, kMaxPerPage); ++i) {
        const uint32_t entry = entries + i * kMenuEntryBytes;
        if (int8_t(base[entry + 5]) < int32_t(kFirstClass)) continue;
        base[entry + 6] = 1;
        base[entry + 7] = 1;
    }
}

bool WantsOwnName(uint32_t esp) {
    constexpr std::array<uint32_t, 5> kPathAndMenu = {0x0015723E, 0x000BE558, 0x000BE708, 0x000BE8AC, 0x00062DFA};
    constexpr uint32_t kTrimmedText = 0x001AED42;
    const uint32_t from = R32(esp);
    if (from == kTrimmedText) {
        const uint32_t caller = R32(esp + 16);
        return caller == 0x000F91A9 || caller == 0x000BE9DD;
    }
    return std::find(kPathAndMenu.begin(), kPathAndMenu.end(), from) != kPathAndMenu.end();
}

uint32_t ListSlot(uint32_t lo, uint32_t hi) {
    const uint32_t used = R32(kCarList + 4);
    const auto same = [](uint32_t slot, uint32_t id_lo, uint32_t id_hi) {
        const uint32_t va = kCarList + kCarListIds + slot * 8;
        return R32(va) == id_lo && R32(va + 4) == id_hi;
    };
    uint32_t donor = 0;
    for (uint32_t i = 0; i < used && i < kCarListCapacity; ++i)
        if (same(i, R32(kMenuCarIds), R32(kMenuCarIds + 4))) donor = i;
    if (used >= kCarListCapacity) return donor;

    uint32_t slot = kCarListCapacity;
    for (uint32_t i = used; i < kCarListCapacity; ++i)
        if (same(i, lo, hi)) slot = i;
    if (slot == kCarListCapacity) {
        static uint32_t next = 0;
        slot = used + next++ % (kCarListCapacity - used);
    }
    for (uint32_t values : kCarListValues)
        W32(kCarList + values + slot * 4, R32(kCarList + values + donor * 4));
    W32(kCarList + kCarListIds + slot * 8, lo);
    W32(kCarList + kCarListIds + slot * 8 + 4, hi);
    return slot;
}

}

X86_FUNC(sub_00157300) {
    const int32_t index = IdArgument(base, ctx.esp);
    if (index < 0) {
        __imp__sub_00157300(ctx, base);
        return;
    }
    const uint32_t from = R32(ctx.esp);
    const bool menu = from == 0x000BCA86 || from == 0x000718F5 || from == 0x00071985;
    ::kernel::Return(ctx, menu ? kFirstClass + PageOf(*Extra(base), uint32_t(index)) : 0, 0);
}

X86_FUNC(sub_00158A60) {
    const int32_t index = IdArgument(base, ctx.esp);
    if (index < 0) {
        __imp__sub_00158A60(ctx, base);
        return;
    }
    uint32_t car = 0;
    if (R32(ctx.esp) == 0x000BD0F8) {
        const Cars& cars = *Extra(base);
        const uint32_t name = cars.name_indices + uint32_t(index) * 4;
        W32(name, TextIndex(cars.name_pointers + uint32_t(index) * 4));
        car = (name - kMenuCarNames) >> 2;
    }
    ::kernel::Return(ctx, car, 0);
}

X86_FUNC(sub_001AECC0) {
    if (IdArgument(base, ctx.esp) >= 0 && !WantsOwnName(ctx.esp)) {
        W32(ctx.esp + 4, R32(kMenuCarIds));
        W32(ctx.esp + 8, R32(kMenuCarIds + 4));
    }
    __imp__sub_001AECC0(ctx, base);
}

X86_FUNC(sub_001571C0) {
    if (ctx.eax == kCarList && IdArgument(base, ctx.esp) >= 0)
        ::kernel::Return(ctx, 1, 2);
    else
        __imp__sub_001571C0(ctx, base);
}

X86_FUNC(sub_001572C0) {
    if (ctx.ecx == kCarList && IdArgument(base, ctx.esp) >= 0)
        ::kernel::Return(ctx, ListSlot(R32(ctx.esp + 4), R32(ctx.esp + 8)), 2);
    else
        __imp__sub_001572C0(ctx, base);
}

X86_FUNC(sub_00157440) {
    const Cars* cars = Extra(base);
    const uint32_t page = R32(ctx.esp + 8) - kFirstClass;
    if (!cars || page >= cars->pages.size()) {
        __imp__sub_00157440(ctx, base);
        return;
    }
    const uint32_t n = R32(ctx.esp + 12);
    const uint64_t id = n < cars->pages[page].count ? cars->ids[cars->pages[page].first + n] : 0;
    ctx.edx = uint32_t(id >> 32);
    ::kernel::Return(ctx, uint32_t(id), 3);
}

X86_FUNC(sub_001574A0) {
    const Cars* cars = Extra(base);
    const uint32_t page = R32(ctx.esp + 4) - kFirstClass;
    if (cars && page < cars->pages.size())
        ::kernel::Return(ctx, cars->pages[page].count, 1);
    else
        __imp__sub_001574A0(ctx, base);
}

X86_FUNC(sub_000BCEF0) {
    const Cars* cars = Extra(base);
    const uint32_t page = ctx.eax - kFirstClass;
    if (cars && page < cars->pages.size())
        ::kernel::Return(ctx, TextIndex(cars->page_pointers + page * 4), 0);
    else
        __imp__sub_000BCEF0(ctx, base);
}

X86_FUNC(sub_0002DDF0) {
    Cars* cars = Extra(base);
    const char* name = reinterpret_cast<const char*>(base + R32(ctx.esp + 4));
    if (cars) {
        for (const Pack& pack : cars->packs) {
            if (std::strncmp(name, pack.prefix.c_str(), pack.prefix.size())) continue;
            uint32_t number = 0;
            for (const char* p = name + pack.prefix.size(); *p >= '0' && *p <= '9' && number <= kMaxCars; ++p)
                number = number * 10 + uint32_t(*p - '0');
            if (number < 1 || number > pack.count) break;
            ::kernel::Return(ctx, Texture(*cars, base, pack.first + number - 1), 1);
            return;
        }
    }
    __imp__sub_0002DDF0(ctx, base);
}

X86_FUNC(sub_000BDF10) {
    const uint32_t menu = ctx.eax;
    __imp__sub_000BDF10(ctx, base);
    const Cars* cars = Extra(base);
    if (!cars || (ctx.eax & 0xFF) || R32(menu + kMenuFilter) != kAnyClass || R32(menu + kMenuMoving)) return;
    if (R32(menu + kMenuClass) != kFirstClass + cars->pages.size() - 1) ctx.eax |= 1;
}

X86_FUNC(sub_000BE250) {
    const uint32_t menu = R32(ctx.esp + 4);
    const Cars* cars = Extra(base);
    if (!cars) {
        __imp__sub_000BE250(ctx, base);
        return;
    }
    const uint32_t last = LastGameClass(base, menu);
    const uint32_t from = R32(menu + kMenuLastClass);
    if (R32(menu + kMenuFilter) == kAnyClass) {
        if (from < kFirstClass && R32(menu + kMenuClass) == last + 1) W32(menu + kMenuClass, kFirstClass);
        if (from == kFirstClass && R32(menu + kMenuClass) == kFirstClass - 1) W32(menu + kMenuClass, last);
    }
    const bool extra = from >= kFirstClass || R32(menu + kMenuClass) >= kFirstClass;
    const uint8_t all_cars = base[menu + kMenuAllCars];
    if (extra) base[menu + kMenuAllCars] = 1;
    __imp__sub_000BE250(ctx, base);
    base[menu + kMenuAllCars] = all_cars;
    if (!extra) return;
    Unlock(base, menu + kMenuEntries, R32(menu + kMenuCount));
    Unlock(base, menu + kMenuLeavingEntries, R32(menu + kMenuLeavingCount));
}

X86_FUNC(sub_000C07E0) {
    const uint32_t view = ctx.esi;
    const uint32_t player = base[view + kViewPlayer];
    const uint32_t id = kPlayers + player * kPlayerBytes + kPlayerCarId;
    const Cars* cars = Extra(base);
    if (player > 1 || !IsTall(cars, IndexOf(cars, R32(id), R32(id + 4)))) {
        __imp__sub_000C07E0(ctx, base);
        return;
    }
    const uint32_t target = R32(view + kViewTargetHeight);
    const uint32_t height = R32(view + kViewHeight);
    const uint32_t distance = R32(view + kViewDistance);
    W32(view + kViewTargetHeight, std::bit_cast<uint32_t>(std::bit_cast<float>(target) + kViewRaise));
    W32(view + kViewHeight, std::bit_cast<uint32_t>(std::bit_cast<float>(height) + kViewRaise));
    W32(view + kViewDistance, std::bit_cast<uint32_t>(std::bit_cast<float>(distance) * kViewZoomOut));
    __imp__sub_000C07E0(ctx, base);
    W32(view + kViewTargetHeight, target);
    W32(view + kViewHeight, height);
    W32(view + kViewDistance, distance);
}
