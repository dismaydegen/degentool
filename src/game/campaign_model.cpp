#include "campaign_model.hpp"
#include "addressing.hpp"
#include "functions.hpp"
#include "iw4structs.hpp"
#include "weapon_lookup.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>

// stb_image is compiled once in draw_helpers.cpp; only its zlib decoder is used.
extern "C" char* stbi_zlib_decode_malloc_guesssize_headerflag(const char* buffer, int len,
    int initial_size, int* outlen, int parse_header);
extern "C" void stbi_image_free(void* retval_from_stbi_load);

namespace iw4::campaign_model
{
    namespace
    {
        // Serialized pointer markers: inline data follows / DB_InsertPointer.
        constexpr std::uint64_t inlineMarker = 0xFFFFFFFFFFFFFFFFull;
        constexpr std::uint64_t insertMarker = 0xFFFFFFFFFFFFFFFEull;

        // x64 2.0.14 sizes (Load_XModel, Load_Material, Load_GfxImage,
        // Load_MaterialTechniqueSet, Load_XModelSurfs, Load_XSurfaceArray).
        constexpr std::size_t xmodelSize = 0x198;
        constexpr std::size_t materialSize = 0x78;
        constexpr std::size_t imageSize = 0x28;
        constexpr std::size_t techsetSize = 0x198;
        constexpr std::size_t surfsSize = 0x30;
        constexpr std::size_t surfaceSize = 88;
        constexpr std::size_t collisionTreeSize = 0x38;
        constexpr std::uint32_t xmodelType = 4;
        constexpr std::uint32_t techsetType = 9;
        constexpr std::uint32_t zoneVersion = 0x114;

        std::uint64_t u64(const unsigned char* p) { std::uint64_t v; std::memcpy(&v, p, 8); return v; }
        std::uint32_t u32(const unsigned char* p) { std::uint32_t v; std::memcpy(&v, p, 4); return v; }
        std::uint16_t u16(const unsigned char* p) { std::uint16_t v; std::memcpy(&v, p, 2); return v; }
        void put64(unsigned char* p, std::uint64_t v) { std::memcpy(p, &v, 8); }
        void put32(unsigned char* p, std::uint32_t v) { std::memcpy(p, &v, 4); }

        bool isLoaded(std::uint64_t pointer) { return pointer == inlineMarker || pointer == insertMarker; }

        class Source
        {
        public:
            Source(const unsigned char* data, std::size_t size, std::size_t pos) : data_(data), size_(size), pos_(pos) {}

            const unsigned char* take(std::size_t count)
            {
                if (pos_ > size_ || count > size_ - pos_)
                    throw BuildError("source zone ends early");
                const unsigned char* at = data_ + pos_;
                pos_ += count;
                return at;
            }

            std::string string()
            {
                if (pos_ >= size_)
                    throw BuildError("source zone ends early");
                const unsigned char* start = data_ + pos_;
                const void* end = std::memchr(start, 0, size_ - pos_);
                if (!end)
                    throw BuildError("unterminated string in source zone");
                const std::size_t length = static_cast<const unsigned char*>(end) - start;
                std::string text(reinterpret_cast<const char*>(start), length);
                pos_ += length + 1;
                return text;
            }

            std::size_t pos() const { return pos_; }

        private:
            const unsigned char* data_;
            std::size_t size_;
            std::size_t pos_;
        };

        struct Output
        {
            void bytes(const void* data, std::size_t count)
            {
                const auto* p = static_cast<const unsigned char*>(data);
                buffer.insert(buffer.end(), p, p + count);
            }
            void string(const std::string& text) { bytes(text.c_str(), text.size() + 1); }
            template <typename T> void value(T v) { bytes(&v, sizeof(v)); }

            std::vector<unsigned char> buffer;
            std::size_t vertexBytes = 0;
            std::size_t indexBytes = 0;
            std::size_t surfaces = 0;
        };

        // The zone's asset list and its block-3 placement. DB_LoadXFile loads
        // the script-string pointer array and strings, then the 16-byte asset
        // entries, into block 3 (each 4-byte aligned). Asset aliases resolve
        // via DB_ConvertOffsetToAlias, so an alias on entry + 8 is that asset.
        class AssetList
        {
        public:
            AssetList(const unsigned char* data, std::size_t size) : data_(data), size_(size)
            {
                if (size < 72)
                    throw BuildError("source zone too small");
                const std::uint32_t stringCount = u32(data + 40);
                count_ = u32(data + 56);
                Source r(data, size, 72);
                std::size_t block = 8ull * stringCount;
                const unsigned char* pointers = r.take(8ull * stringCount);
                strings_.resize(stringCount);
                for (std::uint32_t i = 0; i < stringCount; ++i)
                {
                    const std::uint64_t pointer = u64(pointers + 8ull * i);
                    if (pointer == inlineMarker)
                    {
                        const std::size_t before = r.pos();
                        strings_[i] = r.string();
                        block += r.pos() - before;
                    }
                    else if (pointer)
                    {
                        throw BuildError("aliased script string");
                    }
                }
                blockPos_ = (block + 3) & ~std::size_t{ 3 };
                entries_ = r.take(16ull * count_);
                dataStart_ = r.pos();
            }

            const std::string& scriptString(std::uint16_t id) const
            {
                if (id >= strings_.size() || strings_[id].empty())
                    throw BuildError("bad bone name");
                return strings_[id];
            }

            // ",name" for a techset alias that lands on an asset-list slot.
            std::string techsetReference(std::uint64_t alias, const ModelSpec& spec)
            {
                if (!alias || isLoaded(alias) || ((alias - 1) >> 28) != 3)
                    throw BuildError("technique set is not a block-3 asset alias");
                const std::size_t offset = static_cast<std::size_t>((alias - 1) & 0x0FFFFFFF);
                if (offset < blockPos_ + 8 || (offset - blockPos_) % 16 != 8
                    || (offset - blockPos_) / 16 >= count_)
                    throw BuildError("technique set alias is not an asset-list slot");
                const std::size_t index = (offset - blockPos_) / 16;
                if (u32(entries_ + 16 * index) != techsetType)
                    throw BuildError("technique set alias names a different asset type");
                for (const TechsetName& known : spec.aliasedTechsets)
                    if (known.name && known.asset == index)
                        return std::string(",") + known.name;
                loadTechsetNames();
                const auto found = techsetNames_.find(index);
                if (found == techsetNames_.end() || found->second.empty())
                    throw BuildError("technique set is outside the zone's leading techsets");
                return found->second[0] == ',' ? found->second : "," + found->second;
            }

        private:
            static void skipShader(Source& r)
            {
                const unsigned char* header = r.take(0x20);
                if (u64(header) == inlineMarker)
                    r.string();
                if (u64(header + 16))  // program load def: any non-null pointer is inline
                    r.take(4ull * u16(header + 24));
            }

            static std::string readTechset(Source& r)
            {
                const unsigned char* header = r.take(techsetSize);
                std::string name = u64(header) == inlineMarker ? r.string() : std::string();
                for (int technique = 0; technique < 48; ++technique)
                {
                    if (u64(header + 24 + 8 * technique) != inlineMarker)
                        continue;
                    const unsigned char* techniqueHeader = r.take(16);
                    const std::uint16_t passes = u16(techniqueHeader + 10);
                    const unsigned char* table = r.take(40ull * passes);
                    for (std::uint16_t p = 0; p < passes; ++p)
                    {
                        const unsigned char* entry = table + 40 * p;
                        if (isLoaded(u64(entry)))
                        {
                            const unsigned char* decl = r.take(0xB0);
                            if (u64(decl) == inlineMarker)
                                r.string();
                        }
                        if (isLoaded(u64(entry + 8)))
                            skipShader(r);
                        if (isLoaded(u64(entry + 16)))
                            skipShader(r);
                        if (u64(entry + 32))
                        {
                            const int args = entry[24] + entry[25] + entry[26];
                            const unsigned char* argTable = r.take(16ull * args);
                            for (int a = 0; a < args; ++a)
                            {
                                const std::uint16_t kind = u16(argTable + 16 * a);
                                if ((kind == 1 || kind == 7) && u64(argTable + 16 * a + 8) == inlineMarker)
                                    r.take(16);
                            }
                        }
                    }
                    if (u64(techniqueHeader) == inlineMarker)
                        r.string();
                }
                return name;
            }

            void loadTechsetNames()
            {
                if (techsetsLoaded_)
                    return;
                techsetsLoaded_ = true;
                Source r(data_, size_, dataStart_);
                for (std::size_t i = 0; i < count_ && u32(entries_ + 16 * i) == techsetType; ++i)
                {
                    if (isLoaded(u64(entries_ + 16 * i + 8)))
                        techsetNames_[i] = readTechset(r);
                }
            }

            const unsigned char* data_;
            std::size_t size_;
            std::size_t count_ = 0;
            std::size_t blockPos_ = 0;
            std::size_t dataStart_ = 0;
            const unsigned char* entries_ = nullptr;
            std::vector<std::string> strings_;
            std::map<std::size_t, std::string> techsetNames_;
            bool techsetsLoaded_ = false;
        };

        std::size_t findModel(const unsigned char* data, std::size_t size, const char* name)
        {
            const std::string needle = std::string(name) + '\0';
            for (std::size_t pos = xmodelSize; pos + needle.size() <= size; ++pos)
            {
                const void* hit = std::memchr(data + pos, needle[0], size - pos);
                if (!hit)
                    break;
                pos = static_cast<const unsigned char*>(hit) - data;
                if (pos + needle.size() > size || std::memcmp(data + pos, needle.data(), needle.size()) != 0)
                    continue;
                const unsigned char* header = data + pos - xmodelSize;
                if (u64(header) == inlineMarker && header[8] && header[9] && header[9] <= header[8])
                    return pos - xmodelSize;
            }
            throw BuildError(std::string(name) + " is not stored inline in the source zone");
        }

        // Name-only assets: DB_AddXAsset resolves a leading ',' to the asset
        // already loaded (from another zone, or earlier in this one).
        void referenceTechset(Output& out, const std::string& reference)
        {
            unsigned char header[techsetSize]{};
            put64(header, inlineMarker);
            out.bytes(header, sizeof(header));
            out.string(reference);
        }

        void referenceMaterial(Output& out, const std::string& name)
        {
            unsigned char header[materialSize]{};
            put64(header, inlineMarker);
            out.bytes(header, sizeof(header));
            out.string("," + name);
        }

        void referenceImage(Output& out, const std::string& name)
        {
            unsigned char header[imageSize]{};
            put64(header + 32, inlineMarker);
            out.bytes(header, sizeof(header));
            out.string("," + name);
        }

        void copyImage(Source& r, Output& out)
        {
            const unsigned char* header = r.take(imageSize);
            out.bytes(header, imageSize);
            if (u64(header + 32) == inlineMarker)
                out.string(r.string());
            else if (u64(header + 32))
                throw BuildError("aliased image name");
            if (isLoaded(u64(header)))
            {
                const unsigned char* loadDef = r.take(16);
                const std::uint32_t pixels = u32(loadDef + 12);
                out.bytes(loadDef, 16);
                out.bytes(r.take(pixels), pixels);
            }
            else if (u64(header))
            {
                throw BuildError("aliased image data");
            }
        }

        // Load_Material order: header, name, technique set, texture table and
        // its images, constants, state bits.
        void copyMaterial(Source& r, Output& out, AssetList& assets, const ModelSpec& spec)
        {
            unsigned char header[materialSize];
            std::memcpy(header, r.take(materialSize), materialSize);
            const std::uint64_t techset = u64(header + 88);
            if (isLoaded(techset))
                throw BuildError("inline technique set");
            const std::string techsetReference = techset ? assets.techsetReference(techset, spec) : std::string();
            if (techset)
                put64(header + 88, inlineMarker);
            out.bytes(header, materialSize);
            if (u64(header) == inlineMarker)
                out.string(r.string());
            else if (u64(header))
                throw BuildError("aliased material name");
            if (techset)
                referenceTechset(out, techsetReference);

            const unsigned textures = header[80], constants = header[81], states = header[82];
            if (u64(header + 96) == inlineMarker)
            {
                const unsigned char* source = r.take(16ull * textures);
                std::vector<unsigned char> table(source, source + 16ull * textures);
                for (unsigned t = 0; t < textures; ++t)
                {
                    if (table[16 * t + 7] == 11)
                        throw BuildError("water texture");
                    const std::uint64_t image = u64(&table[16 * t + 8]);
                    if (image && !isLoaded(image))
                        put64(&table[16 * t + 8], inlineMarker);
                }
                out.bytes(table.data(), table.size());
                for (unsigned t = 0; t < textures; ++t)
                {
                    const std::uint64_t image = u64(source + 16 * t + 8);
                    if (isLoaded(image))
                    {
                        copyImage(r, out);
                    }
                    else if (image)
                    {
                        const char* substitute = nullptr;
                        for (const ImageSubstitute& entry : spec.aliasedImages)
                            if (entry.name && entry.semantic == source[16 * t + 7])
                                substitute = entry.name;
                        if (!substitute)
                            throw BuildError("aliased texture without a substitute");
                        referenceImage(out, substitute);
                    }
                }
            }
            else if (u64(header + 96))
            {
                throw BuildError("aliased texture table");
            }
            if (u64(header + 104) == inlineMarker)
                out.bytes(r.take(32ull * constants), 32ull * constants);
            else if (u64(header + 104))
                throw BuildError("aliased constant table");
            if (u64(header + 112) == inlineMarker)
                out.bytes(r.take(8ull * states), 8ull * states);
            else if (u64(header + 112))
                throw BuildError("aliased state bits");
        }

        // Load_XModelSurfs and Load_XSurfaceArray: header, name, surfaces, then
        // per surface blend data, vertices, rigid lists (+ collision trees)
        // and indices. Kept surfaces must be fully inline and are copied
        // verbatim; dropped ones are only read past. Returns the kept
        // surfaces' combined part bits (6 dwords).
        std::array<std::uint32_t, 6> copySurfaces(Source& r, Output& out, std::uint16_t count, std::uint32_t keep)
        {
            const auto kept = [&](std::uint16_t i) { return i < 32 && ((keep >> i) & 1) != 0; };
            std::uint16_t keptCount = 0;
            for (std::uint16_t i = 0; i < count; ++i)
                keptCount += kept(i) ? 1 : 0;

            unsigned char header[surfsSize];
            std::memcpy(header, r.take(surfsSize), surfsSize);
            if (!u64(header + 8))
                throw BuildError("model surfaces without surfaces");
            std::string name;
            if (u64(header) == inlineMarker)
                name = r.string();
            else if (u64(header))
                throw BuildError("aliased surfaces name");
            const unsigned char* surfaces = r.take(surfaceSize * count);

            std::array<std::uint32_t, 6> partBits{};
            for (std::uint16_t i = 0; i < count; ++i)
                if (kept(i))
                    for (int w = 0; w < 6; ++w)
                        partBits[w] |= u32(surfaces + surfaceSize * i + 64 + 4 * w);
            std::memcpy(header + 16, &keptCount, sizeof(keptCount));
            std::memcpy(header + 20, partBits.data(), sizeof(std::uint32_t) * 6);
            out.bytes(header, surfsSize);
            if (u64(header) == inlineMarker)
                out.string(name);
            for (std::uint16_t i = 0; i < count; ++i)
                if (kept(i))
                    out.bytes(surfaces + surfaceSize * i, surfaceSize);

            for (std::uint16_t i = 0; i < count; ++i)
            {
                const unsigned char* s = surfaces + surfaceSize * i;
                const bool emit = kept(i);
                const auto copy = [&](std::size_t bytes) {
                    const unsigned char* data = r.take(bytes);
                    if (emit)
                        out.bytes(data, bytes);
                };
                const auto aliased = [&](const char* what) {
                    if (emit)
                        throw BuildError(what);
                };
                const std::uint16_t verts = u16(s + 2), tris = u16(s + 4);
                if (u64(s + 32) == inlineMarker)
                    copy(2ull * (static_cast<std::int16_t>(u16(s + 24))
                        + 3 * static_cast<std::int16_t>(u16(s + 26)) + 5 * static_cast<std::int16_t>(u16(s + 28))
                        + 7 * static_cast<std::int16_t>(u16(s + 30))));
                else if (u64(s + 32))
                    aliased("aliased blend data");
                if (u64(s + 40) == inlineMarker)
                {
                    copy(32ull * verts);
                    if (emit)
                        out.vertexBytes += 32ull * verts + 16;
                }
                else if (u64(s + 40))
                {
                    aliased("aliased vertices");
                }
                if (u64(s + 56) == inlineMarker)
                {
                    const std::uint32_t lists = u32(s + 48);
                    const unsigned char* table = r.take(16ull * lists);
                    if (emit)
                        out.bytes(table, 16ull * lists);
                    for (std::uint32_t l = 0; l < lists; ++l)
                    {
                        const std::uint64_t tree = u64(table + 16 * l + 8);
                        if (tree == inlineMarker)
                        {
                            const unsigned char* treeHeader = r.take(collisionTreeSize);
                            if (emit)
                                out.bytes(treeHeader, collisionTreeSize);
                            if (u64(treeHeader + 32))
                                copy(16ull * u32(treeHeader + 24));
                            if (u64(treeHeader + 48))
                                copy(2ull * u32(treeHeader + 40));
                        }
                        else if (tree)
                        {
                            aliased("aliased collision tree");
                        }
                    }
                }
                else if (u64(s + 56))
                {
                    aliased("aliased rigid vertex lists");
                }
                if (u64(s + 16) == inlineMarker)
                {
                    copy(6ull * tris);
                    if (emit)
                        out.indexBytes += 6ull * tris + 16;
                }
                else if (u64(s + 16))
                {
                    aliased("aliased indices");
                }
                if (emit)
                    ++out.surfaces;
            }
            return partBits;
        }

        std::uint32_t adler32(const std::vector<unsigned char>& data)
        {
            std::uint32_t a = 1, b = 0;
            for (unsigned char byte : data)
            {
                a = (a + byte) % 65521;
                b = (b + a) % 65521;
            }
            return (b << 16) | a;
        }

        // zlib stream of stored (uncompressed) deflate blocks.
        void appendStoredZlib(std::vector<unsigned char>& file, const std::vector<unsigned char>& data)
        {
            file.push_back(0x78);
            file.push_back(0x01);
            std::size_t pos = 0;
            do
            {
                const std::size_t chunk = data.size() - pos < 0xFFFF ? data.size() - pos : 0xFFFF;
                file.push_back(pos + chunk == data.size() ? 1 : 0);
                const std::uint16_t length = static_cast<std::uint16_t>(chunk);
                const std::uint16_t inverse = static_cast<std::uint16_t>(~length);
                file.push_back(length & 0xFF);
                file.push_back(length >> 8);
                file.push_back(inverse & 0xFF);
                file.push_back(inverse >> 8);
                file.insert(file.end(), data.begin() + pos, data.begin() + pos + chunk);
                pos += chunk;
            } while (pos < data.size());
            const std::uint32_t checksum = adler32(data);
            for (int shift = 24; shift >= 0; shift -= 8)
                file.push_back(static_cast<unsigned char>(checksum >> shift));
        }
    }

    std::vector<unsigned char> buildZone(const unsigned char* zone, std::size_t size,
        const unsigned char (&fileHeader)[21], const ModelSpec& spec)
    {
        AssetList assets(zone, size);
        const std::size_t headerPos = findModel(zone, size, spec.model);
        Source r(zone, size, headerPos);
        unsigned char model[xmodelSize];
        std::memcpy(model, r.take(xmodelSize), xmodelSize);
        const unsigned bones = model[8], roots = model[9], surfaceCount = model[10];
        const unsigned nonRoot = bones - roots;
        for (std::size_t offset : { 40, 48, 56, 64, 72, 80, 88, 344 })
        {
            if (u64(model + offset) != inlineMarker)
                throw BuildError("model data is not inline");
        }
        if (u64(model + 328) || u64(model + 392) || u64(model + 400))
            throw BuildError("model has collision or physics data");
        const std::string modelName = r.string();
        if (modelName != spec.model)
            throw BuildError("model name mismatch");

        // Bone names become this zone's script strings 1..bones.
        std::vector<std::string> boneNames;
        const unsigned char* sourceIds = r.take(2ull * bones);
        for (unsigned i = 0; i < bones; ++i)
            boneNames.push_back(assets.scriptString(u16(sourceIds + 2 * i)));

        Output out;
        out.buffer.resize(40);  // XFile header, filled in last
        out.value<std::uint32_t>(bones + 1);
        out.value<std::uint32_t>(0);
        out.value<std::uint64_t>(inlineMarker);
        out.value<std::uint32_t>(1);
        out.value<std::uint32_t>(0);
        out.value<std::uint64_t>(inlineMarker);
        out.value<std::uint64_t>(0);  // script string 0 is the empty string
        for (unsigned i = 0; i < bones; ++i)
            out.value<std::uint64_t>(inlineMarker);
        for (const std::string& name : boneNames)
            out.string(name);
        out.value<std::uint32_t>(xmodelType);
        out.value<std::uint32_t>(0);
        out.value<std::uint64_t>(inlineMarker);

        // Load_XModel order.
        const std::size_t modelOffset = out.buffer.size();
        out.bytes(model, xmodelSize);
        out.string(modelName);
        for (unsigned i = 0; i < bones; ++i)
            out.value<std::uint16_t>(static_cast<std::uint16_t>(i + 1));
        out.bytes(r.take(nonRoot), nonRoot);                  // parents
        out.bytes(r.take(8ull * nonRoot), 8ull * nonRoot);    // quats
        out.bytes(r.take(12ull * nonRoot), 12ull * nonRoot);  // trans
        out.bytes(r.take(bones), bones);                      // part classification
        out.bytes(r.take(32ull * bones), 32ull * bones);      // base pose

        // Dropping surfaces changes the surface and handle counts. The surface
        // index of every lod but the first would shift, so only single-lod
        // models may drop surfaces.
        if (surfaceCount > 32)
            throw BuildError("too many surfaces");
        const std::uint16_t lod0Count = u16(model + 96 + 4);
        const std::uint32_t keep = spec.keepSurfaces ? spec.keepSurfaces
            : (surfaceCount == 32 ? 0xFFFFFFFFu : (1u << surfaceCount) - 1);
        const auto kept = [&](unsigned i) { return ((keep >> i) & 1) != 0; };
        unsigned keptCount = 0;
        for (unsigned i = 0; i < surfaceCount; ++i)
            keptCount += kept(i) ? 1 : 0;
        if (keptCount != surfaceCount)
        {
            for (int lod = 1; lod < 4; ++lod)
                if (u64(model + 96 + 56 * lod + 8))
                    throw BuildError("surfaces can only be dropped from single-lod models");
            if (u16(model + 96 + 4) != surfaceCount)
                throw BuildError("lod surface count mismatch");
            model[10] = static_cast<unsigned char>(keptCount);
            const std::uint16_t lodCount = static_cast<std::uint16_t>(keptCount);
            std::memcpy(model + 96 + 4, &lodCount, sizeof(lodCount));
            std::memcpy(out.buffer.data() + modelOffset, model, xmodelSize);
        }

        const unsigned char* handles = r.take(8ull * surfaceCount);
        std::vector<unsigned char> handleTable;
        for (unsigned i = 0; i < surfaceCount; ++i)
        {
            if (!kept(i))
                continue;
            unsigned char entry[8];
            std::memcpy(entry, handles + 8 * i, 8);
            const std::uint64_t handle = u64(entry);
            if (handle && !isLoaded(handle))
            {
                if (i >= spec.aliasedMaterials.size() || !spec.aliasedMaterials[i])
                    throw BuildError("aliased material without a known name");
                put64(entry, inlineMarker);
            }
            handleTable.insert(handleTable.end(), entry, entry + 8);
        }
        out.bytes(handleTable.data(), handleTable.size());
        Output discard;
        for (unsigned i = 0; i < surfaceCount; ++i)
        {
            const std::uint64_t handle = u64(handles + 8 * i);
            if (isLoaded(handle))
                copyMaterial(r, kept(i) ? out : discard, assets, spec);
            else if (handle && kept(i))
                referenceMaterial(out, spec.aliasedMaterials[i]);
        }

        for (int lod = 0; lod < 4; ++lod)
        {
            const unsigned char* info = model + 96 + 56 * lod;
            if (isLoaded(u64(info + 8)))
            {
                const std::uint16_t count = lod == 0 ? lod0Count : u16(info + 4);
                const auto partBits = copySurfaces(r, out, count, lod == 0 ? keep : 0xFFFFFFFFu);
                // lodInfo part bits. Load_XModelSurfsFixup copies them from the
                // surfaces at load anyway; only rewritten when surfaces were dropped.
                if (keptCount != surfaceCount)
                    std::memcpy(out.buffer.data() + modelOffset + 96 + 56 * lod + 16, partBits.data(), 24);
            }
            else if (u64(info + 8))
            {
                throw BuildError("aliased model surfaces");
            }
        }
        out.bytes(r.take(28ull * bones), 28ull * bones);  // bone info

        // XFile: data size after this header, external size, block sizes.
        // Blocks 0 (temp) and 3 are sized from the whole stream; 6/7 hold the
        // vertices and indices with per-surface alignment slack.
        std::vector<unsigned char>& stream = out.buffer;
        const std::uint32_t dataSize = static_cast<std::uint32_t>(stream.size() - 40);
        const std::uint32_t generous = static_cast<std::uint32_t>(stream.size() + 0x10000);
        put32(&stream[0], dataSize);
        put32(&stream[4], 0);
        const std::uint32_t blocks[8] = {
            generous, 0, 0, generous, 0, 0,
            static_cast<std::uint32_t>(out.vertexBytes + 0x100),
            static_cast<std::uint32_t>(out.indexBytes + 0x100),
        };
        std::memcpy(&stream[8], blocks, sizeof(blocks));

        std::vector<unsigned char> file;
        const char magic[] = "IWffu100";
        file.insert(file.end(), magic, magic + 8);
        for (int shift = 0; shift < 32; shift += 8)
            file.push_back(static_cast<unsigned char>(zoneVersion >> shift));
        file.insert(file.end(), fileHeader + 12, fileHeader + 21);
        appendStoredZlib(file, stream);
        return file;
    }

    std::vector<unsigned char> readZone(const char* path, unsigned char (&fileHeader)[21])
    {
        FILE* file = nullptr;
        if (fopen_s(&file, path, "rb") || !file)
            throw BuildError(std::string("cannot open ") + path);
        std::vector<unsigned char> raw;
        unsigned char chunk[1 << 16];
        std::size_t read;
        while ((read = std::fread(chunk, 1, sizeof(chunk), file)) > 0)
            raw.insert(raw.end(), chunk, chunk + read);
        std::fclose(file);
        if (raw.size() < 23 || std::memcmp(raw.data(), "IWffu100", 8) != 0 || u32(&raw[8]) != zoneVersion)
            throw BuildError("source zone is not an unsigned version 0x114 fastfile");
        std::memcpy(fileHeader, raw.data(), 21);
        if (raw.size() - 21 > 0x7FFFFFFF)
            throw BuildError("source zone too large");
        int length = 0;
        const int compressed = static_cast<int>(raw.size() - 21);
        char* inflated = stbi_zlib_decode_malloc_guesssize_headerflag(
            reinterpret_cast<const char*>(raw.data() + 21), compressed,
            compressed > 0x3FFFFFFF ? 0x7FFFFFFF : compressed * 2, &length, 1);
        raw.clear();
        raw.shrink_to_fit();
        if (!inflated)
            throw BuildError("source zone does not inflate");
        std::vector<unsigned char> zone(inflated, inflated + length);
        stbi_image_free(inflated);
        return zone;
    }

    // ---------------------------------------------------------------------
    // Engine glue (engine thread unless noted).
    // ---------------------------------------------------------------------
    namespace
    {
        // Verified against iw4mp 2.0.14 (MCP :13337, 2026-10-04).
        constexpr std::uintptr_t loadXAssetsRva = 0x12ED50;
        constexpr unsigned char loadXAssetsSignature[] = {
            0x48, 0x8B, 0xC4, 0x44, 0x89, 0x40, 0x18, 0x89, 0x50, 0x10, 0x48, 0x89,
            0x48, 0x08, 0x48, 0x81, 0xEC, 0x88, 0x00, 0x00, 0x00
        };
        constexpr std::uintptr_t findXAssetEntryRva = 0x12D710;
        constexpr unsigned char findXAssetEntrySignature[] = {
            0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89,
            0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xEA
        };
        constexpr std::uintptr_t getLanguageRva = 0x2930D0;
        constexpr unsigned char getLanguageSignature[] = { 0x48, 0x8B, 0x05, 0xF1, 0x62, 0x52, 0x06, 0xC3 };
        constexpr std::uintptr_t authInflateInitRva = 0x117CA0;
        constexpr unsigned char authInflateInitSignature[] = {
            0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48,
            0x83, 0xEC, 0x20, 0x49, 0x8B, 0xF8, 0x8B, 0xDA, 0x48, 0x8B, 0xF1
        };
        constexpr std::uintptr_t loadStateRva = 0xE83290;     // g_load: zone name at +8
        constexpr std::uintptr_t loadStreamRva = 0xE832E8;    // z_stream used by DB_ReadXFile
        constexpr std::uintptr_t hashReadersRva = 0x166A130;  // db_hashCritSect
        constexpr std::uintptr_t hashWriterRva = 0x166A134;   // held while assets are added
        constexpr std::uintptr_t viewmodelWeaponFlagRva = 0x6D83A0;
        // Map zones load with allocFlags 4 and are freed with the next map
        // (DB_LoadLevelXAssets); the generated zone shares that lifetime.
        constexpr int zoneAllocFlags = 4;

        struct XZoneInfo
        {
            const char* name;
            int allocFlags;
            int freeFlags;
        };
        static_assert(sizeof(XZoneInfo) == 16);

        using LoadXAssetsFn = void (*)(XZoneInfo*, unsigned int, int);
        using FindXAssetEntryFn = const unsigned char* (*)(unsigned int, const char*);
        using GetLanguageFn = const char* (*)();

        using AuthInflateInitFn = std::int64_t (*)(void* stream, int secure, const char* zoneName);

        // The zone generation also needs the inflate detour, or loading it
        // would end in the engine's "Disc read error." fatal error.
        bool bindingsMatch() noexcept
        {
            return inflateInitOriginal
                && signatureMatches(loadXAssetsRva, loadXAssetsSignature, sizeof(loadXAssetsSignature))
                && signatureMatches(findXAssetEntryRva, findXAssetEntrySignature, sizeof(findXAssetEntrySignature))
                && signatureMatches(getLanguageRva, getLanguageSignature, sizeof(getLanguageSignature));
        }

        // Whether DB_LoadXFile is reading one of the generated zones
        // (database thread).
        bool loadingGeneratedZone() noexcept
        {
            __try
            {
                const auto load = *iw4::ptr<std::uintptr_t>(loadStateRva);
                const char* name = load ? reinterpret_cast<const char*>(load + 8) : nullptr;
                if (!name)
                    return false;
                for (const ModelSpec* spec : models)
                    if (spec->outputZone && std::strncmp(name, spec->outputZone, 32) == 0)
                        return true;
                return false;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        struct Slot
        {
            std::atomic<Status> state{ Status::off };
            std::string message = "Off";   // guarded by messageLock
            std::string menuText = "Off";  // guarded by messageLock
            bool enabled = false;
            bool loadRequested = false;
            bool seenLoaded = false;
            ULONGLONG loadRequestedAt = 0;
        };

        Slot slots[modelCount];
        std::mutex messageLock;
        // One build at a time: each briefly holds a whole campaign zone in memory.
        std::atomic<bool> workerRunning{ false };
        std::string zoneDirectory;
        Replacement lastReplacement;

        void setStatus(std::size_t index, Status next, std::string text)
        {
            std::lock_guard<std::mutex> lock(messageLock);
            slots[index].message = std::move(text);
            slots[index].state.store(next, std::memory_order_release);
        }

        std::string label(std::size_t index, const char* suffix)
        {
            return std::string(models[index]->label) + suffix;
        }

        bool fileExists(const std::string& path)
        {
            const DWORD attributes = GetFileAttributesA(path.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
        }

        const char* gameLanguage() noexcept
        {
            __try
            {
                const char* current = reinterpret_cast<GetLanguageFn>(iw4::va(getLanguageRva))();
                return current && *current && strnlen_s(current, 32) < 32 ? current : nullptr;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return nullptr;
            }
        }

        std::string gameDirectory()
        {
            char exe[MAX_PATH]{};
            if (!GetModuleFileNameA(nullptr, exe, sizeof(exe)))
                return {};
            std::string dir(exe);
            dir.erase(dir.find_last_of("\\/") + 1);
            return dir;
        }

        // zone\<language>\ beside the game executable (Sys_GetMapZoneDir for
        // non-"mp_" zones), which is also where the campaign zones live.
        std::string gameZoneDirectory()
        {
            const std::string dir = gameDirectory();
            if (dir.empty())
                return {};
            const char* language = gameLanguage();
            return dir + "zone\\" + (language ? language : "english") + "\\";
        }

        bool requestZoneLoad(const char* name) noexcept
        {
            XZoneInfo info{ name, zoneAllocFlags, 0 };
            __try
            {
                reinterpret_cast<LoadXAssetsFn>(iw4::va(loadXAssetsRva))(&info, 1, 0);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        // Background thread: campaign zone in, generated zone out. No engine calls.
        void buildWorker(std::size_t index, std::string directory)
        {
            const ModelSpec& spec = *models[index];
            const std::string source = directory + spec.sourceZone + ".ff";
            const std::string target = directory + spec.outputZone + ".ff";
            const std::string temporary = target + ".tmp";
            try
            {
                unsigned char header[21];
                std::vector<unsigned char> zone = readZone(source.c_str(), header);
                const std::vector<unsigned char> file = buildZone(zone.data(), zone.size(), header, spec);
                zone.clear();
                zone.shrink_to_fit();
                FILE* out = nullptr;
                if (fopen_s(&out, temporary.c_str(), "wb") || !out)
                    throw BuildError("cannot write " + temporary);
                const bool written = std::fwrite(file.data(), 1, file.size(), out) == file.size();
                std::fclose(out);
                if (!written || !MoveFileExA(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
                {
                    DeleteFileA(temporary.c_str());
                    throw BuildError("cannot write " + target);
                }
                setStatus(index, Status::ready, label(index, " ready - loads in a match"));
            }
            catch (const std::exception& error)
            {
                setStatus(index, Status::failed, label(index, " failed: ") + error.what());
            }
            catch (...)
            {
                setStatus(index, Status::failed, label(index, " failed"));
            }
            workerRunning.store(false, std::memory_order_release);
        }

        // DB_FindXAssetHeader's reader protocol around DB_FindXAssetEntry, so
        // a lookup never creates a default asset.
        const void* loadedAsset(unsigned int type, const char* name) noexcept
        {
            auto* readers = iw4::ptr<volatile LONG>(hashReadersRva);
            auto* writer = iw4::ptr<volatile LONG>(hashWriterRva);
            const void* header = nullptr;
            InterlockedIncrement(readers);
            __try
            {
                for (int spins = 0; *writer && spins < 50; ++spins)
                    Sleep(1);
                if (!*writer)
                {
                    const unsigned char* entry = reinterpret_cast<FindXAssetEntryFn>(
                        iw4::va(findXAssetEntryRva))(type, name);
                    // Entry: type +0, header +8, zone index +16 (0 = default).
                    if (entry && u32(entry) == type && entry[16])
                        header = reinterpret_cast<const void*>(u64(entry + 8));
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                header = nullptr;
            }
            InterlockedDecrement(readers);
            return header;
        }

        bool matchesWeapon(const ModelSpec& spec, const char* name)
        {
            return name && strnlen_s(name, weapon::nameCapacity) < weapon::nameCapacity
                && std::strncmp(name, spec.weaponPrefix, std::strlen(spec.weaponPrefix)) == 0;
        }

        const char* currentWeaponName() noexcept
        {
            const auto* asset = getWeaponCompleteDef(getViewmodelWeaponIndex());
            return asset ? asset->name : nullptr;
        }

        // Same rebuild trigger as the sights: CG_UpdateViewWeaponAnim sees the
        // cached EMP byte differ, restores it and recreates the viewmodel.
        void rebuildViewmodel() noexcept
        {
            __try
            {
                const auto index = getViewmodelWeaponIndex();
                if (!getWeaponCompleteDef(index))
                    return;
                auto* info = iw4::ptr<unsigned char>(viewmodelWeaponFlagRva) + 56 * index;
                if (*reinterpret_cast<std::uint32_t*>(info + 28))
                    info[25] ^= 1;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
        }

        // Sound swaps. x64 layouts (identical in MW2 and MW3 zones):
        // snd_alias_list_t { name +0, head +8, count +16 }, snd_alias_t 136
        // bytes with soundFile at +40 and volMin/volMax/pitchMin/pitchMax at
        // +52, SoundFile { type +0 (1 = loaded), exists +1, union +8 (loadSnd,
        // or StreamedSound's two pointers) }, LoadedSound { name +0, ... }.
        constexpr unsigned int soundType = 11;        // g_assetNames "sound"
        constexpr unsigned int loadedSoundType = 13;  // "loaded_sound"
        constexpr std::size_t aliasSize = 136;
        constexpr std::size_t aliasSoundFile = 40;
        constexpr std::size_t aliasVolPitch = 52;
        constexpr int maxAliases = 8;

        struct SoundFile
        {
            std::uint8_t type;
            std::uint8_t exists;
            std::uint8_t pad[6];
            const void* loadSnd;
            const void* streamName;  // second word of the union, unused when loaded
        };
        static_assert(sizeof(SoundFile) == 24);

        struct SwapState
        {
            const unsigned char* list = nullptr;
            const void* sound = nullptr;
            int count = 0;
            void* originals[maxAliases] = {};
            float volPitch[maxAliases][4] = {};
            bool tuned = false;
            SoundFile file = {};
        };

        SwapState swaps[modelCount][std::tuple_size_v<decltype(ModelSpec::sounds)>];

        bool applySwap(SwapState& state, const SoundSwap& swap, const unsigned char* list, const void* sound) noexcept
        {
            __try
            {
                const int count = *reinterpret_cast<const int*>(list + 16);
                auto* head = *reinterpret_cast<unsigned char* const*>(list + 8);
                if (count < 1 || count > maxAliases || !head)
                    return false;
                state.file = { 1, 1, {}, sound, nullptr };
                state.tuned = swap.volMax > 0.f;
                const float tuning[4] = { swap.volMin, swap.volMax, swap.pitchMin, swap.pitchMax };
                for (int k = 0; k < count; ++k)
                {
                    unsigned char* alias = head + aliasSize * k;
                    void** slot = reinterpret_cast<void**>(alias + aliasSoundFile);
                    state.originals[k] = *slot;
                    *slot = &state.file;
                    if (state.tuned)
                    {
                        std::memcpy(state.volPitch[k], alias + aliasVolPitch, sizeof(tuning));
                        std::memcpy(alias + aliasVolPitch, tuning, sizeof(tuning));
                    }
                }
                state.list = list;
                state.sound = sound;
                state.count = count;
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        void restoreSwap(SwapState& state, bool listAlive) noexcept
        {
            if (state.list && listAlive)
            {
                __try
                {
                    auto* head = *reinterpret_cast<unsigned char* const*>(state.list + 8);
                    for (int k = 0; k < state.count; ++k)
                    {
                        unsigned char* alias = head + aliasSize * k;
                        void** slot = reinterpret_cast<void**>(alias + aliasSoundFile);
                        if (*slot == &state.file)
                            *slot = state.originals[k];
                        if (state.tuned)
                            std::memcpy(alias + aliasVolPitch, state.volPitch[k], sizeof(state.volPitch[k]));
                    }
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                }
            }
            state = SwapState{};
        }

        // Point the aliases at the zone's samples while the model is loaded and
        // wanted; restore them otherwise (including once the zone is freed).
        void updateSounds(std::size_t index, bool active) noexcept
        {
            const ModelSpec& spec = *models[index];
            for (std::size_t s = 0; s < spec.sounds.size(); ++s)
            {
                const SoundSwap& swap = spec.sounds[s];
                SwapState& state = swaps[index][s];
                if (!swap.alias)
                    continue;
                const auto* list = static_cast<const unsigned char*>(loadedAsset(soundType, swap.alias));
                const void* sound = active ? loadedAsset(loadedSoundType, swap.loadedSound) : nullptr;
                if (state.list && (!active || list != state.list || sound != state.sound))
                    restoreSwap(state, list == state.list);
                if (active && list && sound && !state.list)
                    applySwap(state, swap, list, sound);
            }
        }

        void publishMenuText()
        {
            std::lock_guard<std::mutex> lock(messageLock);
            for (Slot& slot : slots)
                slot.menuText = slot.message;
        }
    }

    void update(const std::array<bool, modelCount>& wanted) noexcept
    {
        bool anyWanted = false;
        for (bool flag : wanted)
            anyWanted |= flag;
        if (!baseReady() || !bindingsMatch())
        {
            for (std::size_t i = 0; i < modelCount; ++i)
            {
                slots[i].enabled = false;
                if (wanted[i] && slots[i].state.load() != Status::failed)
                    setStatus(i, Status::failed, label(i, " unavailable: game version not recognised"));
            }
            publishMenuText();
            return;
        }
        if (anyWanted && zoneDirectory.empty())
            zoneDirectory = gameZoneDirectory();
        const ULONGLONG now = GetTickCount64();
        const bool inMatch = getViewmodelWeaponIndex() != 0;
        bool loadPending = false;
        for (const Slot& slot : slots)
            loadPending |= slot.loadRequested && !slot.seenLoaded;

        const char* weaponName = currentWeaponName();
        for (std::size_t i = 0; i < modelCount; ++i)
        {
            const ModelSpec& spec = *models[i];
            Slot& slot = slots[i];
            slot.enabled = wanted[i];
            Status current = slot.state.load(std::memory_order_acquire);

            if (!spec.sourceZone && !spec.outputZone)
            {
                // Already part of multiplayer (common_mp): nothing to build or load.
                const bool present = wanted[i] && loadedAsset(4, spec.model);
                if (!wanted[i] && current != Status::off)
                    setStatus(i, Status::off, "Off");
                else if (present && current != Status::active)
                    setStatus(i, Status::active, label(i, " active"));
                else if (wanted[i] && !present && current != Status::ready)
                    setStatus(i, Status::ready, label(i, " - waiting for a match"));
                continue;
            }

            if (!wanted[i])
            {
                if (current != Status::off && current != Status::building)
                    setStatus(i, Status::off, "Off");
            }
            else if (current == Status::off || current == Status::failed)
            {
                if (fileExists(zoneDirectory + spec.outputZone + ".ff"))
                {
                    setStatus(i, Status::ready, label(i, " ready - loads in a match"));
                }
                else if (!spec.sourceZone)
                {
                    if (current == Status::off)
                        setStatus(i, Status::failed, std::string(spec.outputZone)
                            + ".ff missing - run tools/port_mw3_model.py, then restart");
                }
                else if (current == Status::off && !workerRunning.exchange(true))
                {
                    setStatus(i, Status::building,
                        "Preparing " + std::string(spec.label) + " from " + spec.sourceZone + ".ff...");
                    std::thread(buildWorker, i, zoneDirectory).detach();
                }
            }

            // Zone lifetime: loaded with the map, freed with it, reloaded per map.
            const void* model = loadedAsset(4, spec.model);
            if (model)
            {
                slot.seenLoaded = true;
            }
            else if (slot.seenLoaded || (slot.loadRequested && now - slot.loadRequestedAt > 30000))
            {
                if (slot.loadRequested && !slot.seenLoaded)
                    setStatus(i, Status::failed, label(i, " failed: zone did not load"));
                slot.loadRequested = false;
                slot.seenLoaded = false;
            }

            current = slot.state.load(std::memory_order_acquire);
            if (wanted[i] && !model && !slot.loadRequested && !loadPending && inMatch
                && (current == Status::ready || current == Status::loading || current == Status::active))
            {
                // DB_LoadXAssets copies the name into g_zoneInfo.
                if (requestZoneLoad(spec.outputZone))
                {
                    slot.loadRequested = true;
                    slot.loadRequestedAt = now;
                    loadPending = true;
                    setStatus(i, Status::loading, "Loading " + std::string(spec.label) + "...");
                }
                else
                {
                    setStatus(i, Status::failed, label(i, " failed: zone load faulted"));
                }
            }
            if (wanted[i] && model && current != Status::active)
                setStatus(i, Status::active, label(i, " active"));
            else if (wanted[i] && !model && current == Status::active)
                setStatus(i, Status::ready, label(i, " ready - loads in a match"));
            updateSounds(i, wanted[i] && model);

        }

        // Rebuild the viewmodel whenever the replacement for the held weapon changes.
        const Replacement replacement = replacementFor(weaponName, nullptr);
        if (replacement.gun != lastReplacement.gun || replacement.hands != lastReplacement.hands)
        {
            lastReplacement = replacement;
            rebuildViewmodel();
        }
        publishMenuText();
    }

    bool inflateBindingsMatch() noexcept
    {
        return signatureMatches(inflateInitRva, inflateInitSignature, sizeof(inflateInitSignature))
            && signatureMatches(authInflateInitRva, authInflateInitSignature, sizeof(authInflateInitSignature));
    }

    // DB_InflateInit(secure): for IWffu100 the original raises the fatal
    // error. For the generated zones only, start the same unauthenticated
    // inflate the original would use for a secure zone with auth disabled
    // (DB_AuthLoad_InflateInit with secure = 0 calls inflateInit_ directly).
    std::int64_t inflateInitHook(unsigned int secure)
    {
        if (!secure && loadingGeneratedZone())
        {
            const auto load = *iw4::ptr<std::uintptr_t>(loadStateRva);
            return reinterpret_cast<AuthInflateInitFn>(iw4::va(authInflateInitRva))(
                iw4::ptr<void>(loadStreamRva), 0, reinterpret_cast<const char*>(load + 8));
        }
        return inflateInitOriginal(secure);
    }

    Status status(std::size_t model) noexcept
    {
        return model < modelCount ? slots[model].state.load(std::memory_order_acquire) : Status::off;
    }

    const char* statusText(std::size_t model) noexcept
    {
        // Updated on the engine thread; the menu reads the last frame's copy.
        static thread_local std::string copies[modelCount];
        if (model >= modelCount)
            return "";
        {
            std::lock_guard<std::mutex> lock(messageLock);
            copies[model] = slots[model].menuText;
        }
        return copies[model].c_str();
    }

    Replacement replacementFor(const char* weaponName, const char* gunModelName) noexcept
    {
        Replacement result;
        if (!bindingsMatch())
            return result;
        for (std::size_t i = 0; i < modelCount && !result.gun; ++i)
        {
            const ModelSpec& spec = *models[i];
            if (spec.role != Role::gun || !slots[i].enabled || !matchesWeapon(spec, weaponName))
                continue;
            // Keep the held camo: <camoFrom><suffix> -> <model><suffix>.
            if (spec.camoFrom && gunModelName)
            {
                const std::size_t prefix = std::strlen(spec.camoFrom);
                if (strnlen_s(gunModelName, 64) < 64 && std::strncmp(gunModelName, spec.camoFrom, prefix) == 0
                    && gunModelName[prefix])
                {
                    char camo[96];
                    if (_snprintf_s(camo, sizeof(camo), _TRUNCATE, "%s%s", spec.model, gunModelName + prefix) > 0)
                        result.gun = loadedAsset(4, camo);
                }
            }
            if (!result.gun)
                result.gun = loadedAsset(4, spec.model);
        }
        for (std::size_t i = 0; i < modelCount && !result.hands; ++i)
        {
            const ModelSpec& spec = *models[i];
            if (spec.role == Role::hands && slots[i].enabled && matchesWeapon(spec, weaponName))
                result.hands = loadedAsset(4, spec.model);
        }
        return result;
    }
}
