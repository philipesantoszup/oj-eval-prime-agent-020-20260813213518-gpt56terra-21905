#include "buddy.h"

#include <stdint.h>
#include <stdlib.h>

/* One rank-1 page is 4 KiB.  The arrays are indexed in pages, rather than
 * storing bookkeeping in the supplied memory, so allocation never changes a
 * caller's pages. */
#define PAGE_SIZE 4096U
#define MAX_RANK 16

static unsigned char *pool;
static int page_count;
static int *free_rank;       /* nonzero only at the first page of a free block */
static int *allocated_rank;  /* nonzero only at the pointer which was returned */
static int *page_rank;       /* rank of the (free or allocated) block at a page */
static int *next_free;
static int *prev_free;
static int free_head[MAX_RANK + 1];
static int free_count[MAX_RANK + 1];

static int pages_for_rank(int rank)
{
    return 1 << (rank - 1);
}

static void release_bookkeeping(void)
{
    free(free_rank);
    free(allocated_rank);
    free(page_rank);
    free(next_free);
    free(prev_free);
    pool = NULL;
    page_count = 0;
    free_rank = allocated_rank = page_rank = next_free = prev_free = NULL;
}

static void set_page_rank(int start, int rank)
{
    int i, end = start + pages_for_rank(rank);
    for (i = start; i < end; ++i)
        page_rank[i] = rank;
}

/* Add and remove are O(1).  There is at most one free block beginning at a
 * given page, which also makes the buddy lookup unambiguous. */
static void add_free_block(int start, int rank)
{
    int old = free_head[rank];
    free_rank[start] = rank;
    prev_free[start] = -1;
    next_free[start] = old;
    if (old >= 0)
        prev_free[old] = start;
    free_head[rank] = start;
    ++free_count[rank];
    set_page_rank(start, rank);
}

static void remove_free_block(int start, int rank)
{
    int before = prev_free[start], after = next_free[start];
    if (before >= 0)
        next_free[before] = after;
    else
        free_head[rank] = after;
    if (after >= 0)
        prev_free[after] = before;
    free_rank[start] = 0;
    next_free[start] = prev_free[start] = -1;
    --free_count[rank];
}

/* Return the page index for an exactly page-aligned address in this pool. */
static int page_index(const void *p)
{
    uintptr_t address, base, bytes;
    if (p == NULL || pool == NULL)
        return -1;
    address = (uintptr_t)p;
    base = (uintptr_t)pool;
    bytes = (uintptr_t)page_count * PAGE_SIZE;
    if (address < base || address - base >= bytes ||
        (address - base) % PAGE_SIZE != 0)
        return -1;
    return (int)((address - base) / PAGE_SIZE);
}

int init_page(void *p, int pgcount)
{
    int i, start, remaining;

    if (p == NULL || pgcount <= 0)
        return -EINVAL;

    release_bookkeeping();
    pool = (unsigned char *)p;
    page_count = pgcount;
    free_rank = (int *)calloc((size_t)pgcount, sizeof(*free_rank));
    allocated_rank = (int *)calloc((size_t)pgcount, sizeof(*allocated_rank));
    page_rank = (int *)calloc((size_t)pgcount, sizeof(*page_rank));
    next_free = (int *)malloc((size_t)pgcount * sizeof(*next_free));
    prev_free = (int *)malloc((size_t)pgcount * sizeof(*prev_free));
    if (free_rank == NULL || allocated_rank == NULL || page_rank == NULL ||
        next_free == NULL || prev_free == NULL) {
        release_bookkeeping();
        return -ENOSPC;
    }

    for (i = 0; i <= MAX_RANK; ++i) {
        free_head[i] = -1;
        free_count[i] = 0;
    }
    for (i = 0; i < pgcount; ++i)
        next_free[i] = prev_free[i] = -1;

    /* A non-power-of-two pool is represented by a greedy, aligned partition
       into legal blocks.  Thus no memory is silently discarded. */
    start = 0;
    remaining = pgcount;
    while (remaining > 0) {
        int rank = MAX_RANK;
        while (rank > 1 && pages_for_rank(rank) > remaining)
            --rank;
        add_free_block(start, rank);
        start += pages_for_rank(rank);
        remaining -= pages_for_rank(rank);
    }
    return OK;
}

void *alloc_pages(int rank)
{
    int r, start;
    if (rank < 1 || rank > MAX_RANK)
        return ERR_PTR(-EINVAL);
    if (pool == NULL)
        return ERR_PTR(-ENOSPC);

    for (r = rank; r <= MAX_RANK && free_head[r] < 0; ++r)
        ;
    if (r > MAX_RANK)
        return ERR_PTR(-ENOSPC);

    start = free_head[r];
    remove_free_block(start, r);
    while (r > rank) {
        int right;
        --r;
        right = start + pages_for_rank(r);
        /* Insert right first so the left half is selected next in a simple
           LIFO free list, retaining deterministic low-address allocation. */
        add_free_block(right, r);
        add_free_block(start, r);
        remove_free_block(start, r);
    }
    allocated_rank[start] = rank;
    set_page_rank(start, rank);
    return pool + (size_t)start * PAGE_SIZE;
}

int return_pages(void *p)
{
    int start = page_index(p);
    int rank, size, buddy;
    if (start < 0 || allocated_rank[start] == 0)
        return -EINVAL;

    rank = allocated_rank[start];
    allocated_rank[start] = 0;
    add_free_block(start, rank);

    while (rank < MAX_RANK) {
        size = pages_for_rank(rank);
        buddy = start ^ size;
        if (buddy < 0 || buddy + size > page_count || free_rank[buddy] != rank)
            break;
        remove_free_block(start, rank);
        remove_free_block(buddy, rank);
        if (buddy < start)
            start = buddy;
        ++rank;
        add_free_block(start, rank);
    }
    return OK;
}

int query_ranks(void *p)
{
    int index = page_index(p);
    if (index < 0)
        return -EINVAL;
    return page_rank[index];
}

int query_page_counts(int rank)
{
    if (rank < 1 || rank > MAX_RANK)
        return -EINVAL;
    return free_count[rank];
}
