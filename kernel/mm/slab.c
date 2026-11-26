#include "slab.h"
#include "buddy.h"
#include "address_space.h"
#include "kprintf.h"
#include "spinlock.h"

#define MAX_CACHES 32
static struct kmem_cache *cache_list[MAX_CACHES];
static int cache_count = 0;
static struct spinlock slab_lock = SPINLOCK_INITIALIZER;

struct kmem_cache *kmem_cache_create(const char *name, uint64_t object_size) {
    if (!name || object_size == 0 || object_size > 4096) return 0;

    object_size = (object_size + 15) & ~15ULL;
    if (object_size > 4096) return 0;

    void *cache_mem = alloc_pages(0);
    if (!cache_mem) return 0;

    struct kmem_cache *cache =
        (struct kmem_cache *)(DIRECT_MAP_BASE + (uint64_t)cache_mem);

    int i = 0;
    while (name[i] && i < SLAB_MAX_NAME - 1) {
        cache->name[i] = name[i];
        i++;
    }
    cache->name[i] = 0;

    uint64_t per_slab = 4096 / object_size;
    if (per_slab > SLAB_MAX_OBJECTS) per_slab = SLAB_MAX_OBJECTS;

    cache->object_size = object_size;
    cache->objects_per_slab = per_slab;
    cache->total_objects = 0;
    cache->used_objects = 0;
    cache->free_list = 0;
    cache->slab_list = 0;
    cache->bucket_index = -1;

    irq_flags_t flags = spin_lock_irqsave(&slab_lock);
    if (cache_count >= MAX_CACHES) {
        spin_unlock_irqrestore(&slab_lock, flags);
        free_pages(cache_mem, 0);
        return 0;
    }
    cache_list[cache_count++] = cache;
    spin_unlock_irqrestore(&slab_lock, flags);

    kprintf("  SLAB: created cache '%s' (obj=%d, per_slab=%d)\n",
            cache->name, cache->object_size, cache->objects_per_slab);

    return cache;
}

static int slab_grow(struct kmem_cache *cache) {
    void *page_phys = alloc_pages(0);
    if (!page_phys) return -1;

    uint64_t page_virt = DIRECT_MAP_BASE + (uint64_t)page_phys;
    struct page *pg = page_from_phys((uint64_t)page_phys);
    if (!pg) {
        free_pages(page_phys, 0);
        return -1;
    }
    pg->flags = PAGE_FLAG_SLAB;
    pg->cache = cache;
    pg->order = 0;

    uint8_t *obj_start = (uint8_t *)page_virt;
    for (uint64_t i = 0; i < cache->objects_per_slab; i++) {
        uint8_t *obj = obj_start + i * cache->object_size;
        *(void **)obj = cache->free_list;
        cache->free_list = obj;
    }

    pg->next = (struct page *)cache->slab_list;
    cache->slab_list = (void *)pg;

    cache->total_objects += cache->objects_per_slab;

    return 0;
}

void *kmem_cache_alloc(struct kmem_cache *cache) {
    if (!cache) return 0;

    irq_flags_t flags = spin_lock_irqsave(&slab_lock);
    int grew = 0;

    if (!cache->free_list) {
        if (slab_grow(cache) != 0) {
            spin_unlock_irqrestore(&slab_lock, flags);
            return 0;
        }
        grew = 1;
    }

    void *obj = cache->free_list;
    cache->free_list = *(void **)obj;
    cache->used_objects++;

    uint64_t total_objects = cache->total_objects;
    uint64_t objects_per_slab = cache->objects_per_slab;

    spin_unlock_irqrestore(&slab_lock, flags);

    if (grew) {
        kprintf("  SLAB: grew '%s' by %d objects (total=%d)\n",
                cache->name, objects_per_slab, total_objects);
    }

    return obj;
}

void kmem_cache_free(struct kmem_cache *cache, void *ptr) {
    if (!cache || !ptr) return;

    irq_flags_t flags = spin_lock_irqsave(&slab_lock);

    if (cache->used_objects == 0) {
        spin_unlock_irqrestore(&slab_lock, flags);
        return;
    }

    struct page *pg = page_from_virt((uint64_t)ptr);
    if (!pg || pg->flags != PAGE_FLAG_SLAB || pg->cache != cache) {
        spin_unlock_irqrestore(&slab_lock, flags);
        return;
    }

    uint64_t page_virt = page_to_virt(pg);
    uint64_t offset = (uint64_t)ptr - page_virt;
    if (offset >= cache->objects_per_slab * cache->object_size ||
        offset % cache->object_size != 0) {
        spin_unlock_irqrestore(&slab_lock, flags);
        return;
    }

    void *free_obj = cache->free_list;
    void *previous_free_obj = 0;
    void *bad_free_obj = 0;
    uint64_t scanned = 0;

    while (free_obj && scanned < cache->total_objects) {
        struct page *free_pg = page_from_virt((uint64_t)free_obj);

        if (!free_pg ||
            free_pg->flags != PAGE_FLAG_SLAB ||
            free_pg->cache != cache) {
            bad_free_obj = free_obj;
            break;
        }

        uint64_t free_page_virt = page_to_virt(free_pg);
        uint64_t free_offset = (uint64_t)free_obj - free_page_virt;

        if (free_offset >= cache->objects_per_slab * cache->object_size ||
            free_offset % cache->object_size != 0) {
            bad_free_obj = free_obj;
            break;
        }

        if (free_obj == ptr) {
            spin_unlock_irqrestore(&slab_lock, flags);
            return;
        }

        previous_free_obj = free_obj;
        free_obj = *(void **)free_obj;
        scanned++;
    }

    if (free_obj && !bad_free_obj) bad_free_obj = free_obj;

    if (bad_free_obj) {
        spin_unlock_irqrestore(&slab_lock, flags);
        kprintf("[SLAB CORRUPT] cache=%s freeing=%x previous=%x bad=%x\n",
                cache->name, (uint64_t)ptr,
                (uint64_t)previous_free_obj, (uint64_t)bad_free_obj);
        return;
    }

    *(void **)ptr = cache->free_list;
    cache->free_list = ptr;
    cache->used_objects--;

    spin_unlock_irqrestore(&slab_lock, flags);
}

void kmem_cache_debug_validate(struct kmem_cache *cache, const char *where) {
    if (!cache) return;

    irq_flags_t flags = spin_lock_irqsave(&slab_lock);
    void *free_obj = cache->free_list;
    void *previous_free_obj = 0;
    void *bad_free_obj = 0;
    uint64_t scanned = 0;

    while (free_obj && scanned < cache->total_objects) {
        struct page *free_pg = page_from_virt((uint64_t)free_obj);

        if (!free_pg ||
            free_pg->flags != PAGE_FLAG_SLAB ||
            free_pg->cache != cache) {
            bad_free_obj = free_obj;
            break;
        }

        uint64_t free_page_virt = page_to_virt(free_pg);
        uint64_t free_offset = (uint64_t)free_obj - free_page_virt;

        if (free_offset >= cache->objects_per_slab * cache->object_size ||
            free_offset % cache->object_size != 0) {
            bad_free_obj = free_obj;
            break;
        }

        previous_free_obj = free_obj;
        free_obj = *(void **)free_obj;
        scanned++;
    }

    if (free_obj && !bad_free_obj) bad_free_obj = free_obj;
    spin_unlock_irqrestore(&slab_lock, flags);

    if (bad_free_obj) {
        kprintf("[SLAB CHECK] stage=%s cache=%s previous=%x bad=%x\n",
                where, cache->name,
                (uint64_t)previous_free_obj, (uint64_t)bad_free_obj);
    }
}

void slab_dump_stats(void) {
    struct slab_stats {
        char name[SLAB_MAX_NAME];
        uint64_t object_size;
        uint64_t objects_per_slab;
        uint64_t used_objects;
        uint64_t total_objects;
    } stats[MAX_CACHES];

    uint64_t count;
    irq_flags_t flags = spin_lock_irqsave(&slab_lock);

    count = cache_count;
    for (uint64_t i = 0; i < count; i++) {
        struct kmem_cache *cache = cache_list[i];
        uint64_t j = 0;

        while (j + 1 < SLAB_MAX_NAME && cache->name[j]) {
            stats[i].name[j] = cache->name[j];
            j++;
        }
        stats[i].name[j] = 0;

        stats[i].object_size = cache->object_size;
        stats[i].objects_per_slab = cache->objects_per_slab;
        stats[i].used_objects = cache->used_objects;
        stats[i].total_objects = cache->total_objects;
    }

    spin_unlock_irqrestore(&slab_lock, flags);

    kprintf("  SLAB: %d caches\n", count);
    for (uint64_t i = 0; i < count; i++) {
        kprintf("    '%s': obj_size=%d per_slab=%d used=%d total=%d\n",
                stats[i].name, stats[i].object_size,
                stats[i].objects_per_slab, stats[i].used_objects,
                stats[i].total_objects);
    }
}
