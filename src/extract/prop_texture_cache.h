#pragma once

#include "internal.h"
#include <mutex>
#include <unordered_map>

namespace castlemist::extract {

// One cache per map/zone load. Only the lookup holds the mutex. Decoders
// working on different files can still run concurrently.
struct PropTextureCache {
    explicit PropTextureCache(int edge) : maxEdge(edge) {}

    std::shared_ptr<const ModelTextureCPU> get(Gw2Dat& dat,uint32_t fileId) {
        Entry* entry;
        {
            std::lock_guard lock(mutex);
            entry=&files[fileId]; // rehash leaves references to elements valid
        }
        std::call_once(entry->once,[&] {
            auto tex=std::make_shared<ModelTextureCPU>();
            if (decode_texture_by_fileid(dat,fileId,*tex,maxEdge))
                entry->texture=std::move(tex);
        });
        return entry->texture;
    }

private:
    struct Entry {
        std::once_flag once;
        std::shared_ptr<const ModelTextureCPU> texture;
    };
    int maxEdge;
    std::mutex mutex;
    std::unordered_map<uint32_t,Entry> files;
};

} // namespace castlemist::extract
