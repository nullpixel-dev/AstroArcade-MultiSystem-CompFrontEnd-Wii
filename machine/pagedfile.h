// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// A big read-only file (a CPS+ set's 32 MiB of extra graphics, 24 MiB of extra samples) held a few pages at a time in
// memory, the least recently used page let go: for a Wii, which has room for the rest of the game but not for these.
// The pages are read from wherever `read` gets them (an archive's stored file, a file on the SD card). Not thread safe.
#pragma once

#include <cstdint>
#include <cstring>
#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <vector>
#if defined(HW_RVL)
#include <ogc/lwp.h>
#include <ogc/mutex.h>
#include <ogc/semaphore.h>
#define PAGEDFILE_AHEAD 1 // (the Wii: a helper thread reads pages ahead; elsewhere every read is done when it is needed)
#endif

namespace cps2recomp {

class PagedFile {
public:
    using Read = std::function<bool(uint64_t at, uint8_t *out, size_t size)>;

    // pageSize: a power of two; pages: how many are kept
    PagedFile(Read read, uint64_t size, size_t pageSize, int pages)
        : m_read(std::move(read))
        , m_size(size)
        , m_shift(Log2(pageSize))
        , m_pageSize(pageSize)
        , m_slotOf((size + pageSize - 1) / pageSize, -1)
        , m_page(static_cast<size_t>(pages) * pageSize)
        , m_stamp(pages, 0)
        , m_which(pages, -1) {}
    ~PagedFile() {
        StopAhead();
    }
    PagedFile(const PagedFile &) = delete;
    PagedFile &operator=(const PagedFile &) = delete;

    // Read-ahead (the Wii): a helper thread reads the `ahead` pages after each page that had to be read, and a sample voice's next page,
    // into `stage` spare pages, so that when the game reaches them they are copied in instead of read from the card on the game's thread.
    // The game thread still reads a page itself if the helper has not got to it. Start it after Preload. prio: above the game's thread,
    // which waits for the frame by yielding (the helper sleeps in the card reads, so it takes almost no time from the game).
    void StartAhead(int stage, int ahead, int prio) {
#ifdef PAGEDFILE_AHEAD
        if (m_ahead || stage <= 0) {
            return;
        }
        m_stageBytes.assign(static_cast<size_t>(stage) * m_pageSize, 0);
        m_staged.assign(stage, Staged());
        m_runBuf.assign(static_cast<size_t>(kMaxRun) * m_pageSize, 0);
        m_aheadPages = ahead;
        LWP_MutexInit(&m_io, false);
        LWP_MutexInit(&m_mx, false);
        LWP_SemInit(&m_sem, 0, 1 << 20);
        m_quit = false;
        m_ahead = LWP_CreateThread(&m_thr, &PagedFile::AheadEntry, this, nullptr, 16 * 1024, prio) == 0;
#else
        (void)stage;
        (void)ahead;
        (void)prio;
#endif
    }
    void StopAhead() {
#ifdef PAGEDFILE_AHEAD
        if (!m_ahead) {
            return;
        }
        m_quit = true;
        LWP_SemPost(m_sem);
        LWP_JoinThread(m_thr, nullptr);
        m_ahead = false;
        LWP_SemDestroy(m_sem);
        LWP_MutexDestroy(m_mx);
        LWP_MutexDestroy(m_io);
#endif
    }
    bool Ahead() const {
#ifdef PAGEDFILE_AHEAD
        return m_ahead;
#else
        return false;
#endif
    }
    // pages the helper had ready when the game wanted them, and pages it read
    uint64_t aheadHits = 0, aheadReads = 0;
    uint64_t aheadMerged = 0; // (pages that came in another page's read: reads saved by reading runs in one go)

    uint64_t Size() const {
        return m_size;
    }
    size_t PageSize() const {
        return m_pageSize;
    }
    // `size` bytes at `at`, which must not cross a page (tiles, aligned, do not); null past the end or if a read failed
    const uint8_t *Get(uint64_t at, size_t size) {
        if (at + size > m_size) {
            return nullptr;
        }
        const int slot = Slot(at >> m_shift);
        return slot < 0 ? nullptr : &m_page[static_cast<size_t>(slot) * m_pageSize + (at & (m_pageSize - 1))];
    }
    // As Get, but a page that is not in memory is not read here (with the helper running): it is asked for, `later` is set and null is
    // returned, so that the caller draws without it this frame instead of stalling the frame on the stick. If the helper cannot take it
    // (all its spare pages busy), the page is read here as Get does.
    const uint8_t *GetOrAsk(uint64_t at, size_t size, bool &later) {
        later = false;
#ifdef PAGEDFILE_AHEAD
        if (m_ahead && at + size <= m_size && m_slotOf[at >> m_shift] < 0) {
            const uint64_t page = at >> m_shift;
            int state = 0;
            LWP_MutexLock(m_mx);
            for (auto &st : m_staged) {
                if (st.state != 0 && st.page == static_cast<int64_t>(page)) {
                    state = st.state;
                    break;
                }
            }
            LWP_MutexUnlock(m_mx);
            if (state == 1 || (state == 0 && Queue(page))) {
                later = true;
                deferred++;
                return nullptr;
            }
        }
#endif
        return Get(at, size);
    }
    uint64_t deferred = 0; // (pages drawn without for a frame or two, being read by the helper)
    // One byte (0 past the end): for a reader that moves through the file in order, as a sample voice does. When it
    // moves into the second half of a page, the next page is read ahead.
    uint8_t Byte(uint64_t at) {
        const uint64_t page = at >> m_shift;
        if (page != m_lastPage) {
            if (at >= m_size) {
                return 0;
            }
            const int slot = Slot(page);
            if (slot < 0) {
                return 0;
            }
            m_lastPage = page;
            m_lastPtr = &m_page[static_cast<size_t>(slot) * m_pageSize];
        }
        if ((at & (m_pageSize - 1)) == (m_pageSize >> 1) && page + 1 < m_slotOf.size() && m_slotOf[page + 1] < 0) {
#ifdef PAGEDFILE_AHEAD
            if (m_ahead) {
                Queue(page + 1);
                return m_lastPtr[at & (m_pageSize - 1)];
            }
#endif
            Slot(page + 1);
            // (the read may have let the page just used go: take it again)
            m_lastPage = ~0ull;
            return Byte(at);
        }
        return m_lastPtr[at & (m_pageSize - 1)];
    }
    // As Byte, but (with the helper running) a page that is not in memory is not read here: it is asked for, `later` is set and 0
    // returned, so that a sample voice waits a few ms for its page (the caller holds the voice's place) instead of stalling the
    // whole frame on the stick. If the helper cannot take it (all its spare pages busy), the page is read here as Byte does.
    uint8_t ByteOrAsk(uint64_t at, bool &later) {
        later = false;
#ifdef PAGEDFILE_AHEAD
        if (m_ahead && at < m_size) {
            const uint64_t page = at >> m_shift;
            if (m_slotOf[page] < 0) {
                int state = 0;
                LWP_MutexLock(m_mx);
                for (auto &st : m_staged) {
                    if (st.state != 0 && st.page == static_cast<int64_t>(page)) {
                        state = st.state;
                        break;
                    }
                }
                LWP_MutexUnlock(m_mx);
                if (state == 1 || (state == 0 && Queue(page))) {
                    later = true;
                    deferred++;
                    return 0;
                }
            }
        }
#endif
        return Byte(at);
    }
    // Reads the page that has `at` if it is not here (a guess at what is needed soon)
    // (with the helper running, the page is only asked for: the helper reads it while the game runs, and the game copies it in
    // when it draws with it. Read here, it would stall the game thread just the same, only earlier in the frame.)
    void Prefetch(uint64_t at) {
        if (at >= m_size) {
            return;
        }
#ifdef PAGEDFILE_AHEAD
        if (m_ahead) {
            Queue(at >> m_shift);
            return;
        }
#endif
        Slot(at >> m_shift);
    }

    // The pages that are in memory now (ascending), and reading a list of pages in (ascending: the file is read forward, which is fast)
    std::vector<uint32_t> ResidentPages() const {
        std::vector<uint32_t> v;
        for (const auto w : m_which) {
            if (w >= 0) {
                v.push_back(static_cast<uint32_t>(w));
            }
        }
        std::sort(v.begin(), v.end());
        return v;
    }
    void Preload(const std::vector<uint32_t> &pages) {
        for (const uint32_t p : pages) {
            if (p < m_slotOf.size()) {
                Slot(p);
            }
        }
    }
    uint64_t hits = 0, misses = 0, failed = 0;
    // Diagnostics: the page reads that took over 4 ms and the longest read (ms) since the last TakeReadStats
    unsigned slowReads = 0, longestMs = 0;
    void TakeReadStats(unsigned &slow, unsigned &longest) {
        slow = slowReads;
        longest = longestMs;
        slowReads = longestMs = 0;
    }
    // How many pages can be kept
    int Capacity() const {
        return static_cast<int>(m_which.size());
    }
    // Pages in memory and how many are kept
    int Resident() const {
        int n = 0;
        for (int w : m_which) {
            n += w >= 0;
        }
        return n;
    }

private:
    static unsigned Log2(size_t v) {
        unsigned n = 0;
        while ((static_cast<size_t>(1) << n) < v) {
            n++;
        }
        return n;
    }
    int Slot(uint64_t page) {
        const int found = m_slotOf[page];
        if (found >= 0) {
            hits++;
            m_stamp[found] = ++m_clock;
            return found;
        }
        misses++;
        int victim = 0;
        for (size_t s = 0; s < m_stamp.size(); s++) {
            if (m_which[s] < 0) {
                victim = static_cast<int>(s);
                break;
            }
            if (m_stamp[s] < m_stamp[victim]) {
                victim = static_cast<int>(s);
            }
        }
        if (m_which[victim] >= 0) {
            m_slotOf[m_which[victim]] = -1;
            if (m_lastPage == static_cast<uint64_t>(m_which[victim])) {
                m_lastPage = ~0ull;
            }
            m_which[victim] = -1;
        }
        uint8_t *at = &m_page[static_cast<size_t>(victim) * m_pageSize];
        const uint64_t first = page << m_shift;
        const size_t want = static_cast<size_t>(std::min<uint64_t>(m_pageSize, m_size - first));
        bool ok = false, got = false;
#ifdef PAGEDFILE_AHEAD
        if (m_ahead) {
            got = TakeStaged(page, at, want);
            if (got) {
                ok = true;
                aheadHits++;
            }
        }
#endif
        if (!got) {
            const auto began = std::chrono::steady_clock::now();
#ifdef PAGEDFILE_AHEAD
            if (m_ahead) {
                LWP_MutexLock(m_io); // (the helper reads the same file)
                got = TakeStaged(page, at, want); // (the helper may have been reading this very page while the game waited for it)
                if (got) {
                    aheadHits++;
                }
            }
#endif
            ok = got || m_read(first, at, want);
#ifdef PAGEDFILE_AHEAD
            if (m_ahead) {
                LWP_MutexUnlock(m_io);
            }
#endif
            const unsigned ms = static_cast<unsigned>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count());
            if (ms > 4) {
                slowReads++;
            }
            longestMs = std::max(longestMs, ms);
        }
        if (!ok) {
            failed++;
            return -1;
        }
        if (want < m_pageSize) {
            memset(at + want, 0, m_pageSize - want);
        }
        m_which[victim] = static_cast<int64_t>(page);
        m_slotOf[page] = victim;
        m_stamp[victim] = ++m_clock;
#ifdef PAGEDFILE_AHEAD
        if (m_ahead && !got) {
            for (int k = 1; k <= m_aheadPages; k++) {
                Queue(page + k);
            }
        }
#endif
        return victim;
    }

#ifdef PAGEDFILE_AHEAD
    // spare pages: 0 free, 1 wanted (the helper owns it while it reads), 2 read and waiting for the game
    struct Staged {
        int64_t page = -1;
        volatile int state = 0;
    };
    // (game thread) asks the helper for a page that is not in memory and not asked for already
    // (true: the page is with the helper, asked for now or before)
    bool Queue(uint64_t page) {
        if (page >= m_slotOf.size() || m_slotOf[page] >= 0) {
            return false;
        }
        LWP_MutexLock(m_mx);
        int pick = -1;
        const int n = static_cast<int>(m_staged.size());
        for (int i = 0; i < n; i++) {
            if (m_staged[i].state != 0 && m_staged[i].page == static_cast<int64_t>(page)) {
                LWP_MutexUnlock(m_mx);
                return true;
            }
        }
        for (int i = 0; i < n && pick < 0; i++) {
            if (m_staged[i].state == 0) {
                pick = i;
            }
        }
        for (int t = 0; t < n && pick < 0; t++) { // (all busy: the oldest page that is read and still waiting is given up)
            const int i = static_cast<int>(m_stageHand++ % n);
            if (m_staged[i].state == 2) {
                pick = i;
            }
        }
        if (pick >= 0) {
            m_staged[pick].page = static_cast<int64_t>(page);
            m_staged[pick].state = 1;
        }
        LWP_MutexUnlock(m_mx);
        if (pick >= 0) {
            LWP_SemPost(m_sem);
        }
        return pick >= 0;
    }
    // (game thread) the page from a spare page if the helper has read it
    bool TakeStaged(uint64_t page, uint8_t *out, size_t want) {
        LWP_MutexLock(m_mx);
        bool got = false;
        for (auto &st : m_staged) {
            if (st.state == 2 && st.page == static_cast<int64_t>(page)) {
                memcpy(out, &m_stageBytes[static_cast<size_t>(&st - &m_staged[0]) * m_pageSize], want);
                st.state = 0;
                st.page = -1;
                got = true;
                break;
            }
        }
        LWP_MutexUnlock(m_mx);
        return got;
    }
    static void *AheadEntry(void *self) {
        static_cast<PagedFile *>(self)->AheadMain();
        return nullptr;
    }
    void AheadMain() {
        for (;;) {
            LWP_SemWait(m_sem);
            if (m_quit) {
                break;
            }
            for (;;) {
                // the wanted pages that follow each other (up to kMaxRun) are read in one go: on the Wii's USB each read costs a few ms
                // whatever its size, and a new fighter's sprites are a run of pages asked for together
                int slot[kMaxRun];
                int len = 0;
                uint64_t start = 0;
                LWP_MutexLock(m_mx);
                for (size_t k = 0; k < m_staged.size(); k++) {
                    if (m_staged[k].state == 1) {
                        slot[0] = static_cast<int>(k);
                        start = static_cast<uint64_t>(m_staged[k].page);
                        len = 1;
                        break;
                    }
                }
                if (len) {
                    for (bool grew = true; grew && len < kMaxRun;) { // (backward: an earlier page of the run asked for after this one)
                        grew = false;
                        for (size_t k = 0; k < m_staged.size(); k++) {
                            if (m_staged[k].state == 1 && start > 0 && m_staged[k].page == static_cast<int64_t>(start - 1)) {
                                for (int j = len; j > 0; j--) slot[j] = slot[j - 1];
                                slot[0] = static_cast<int>(k);
                                start--;
                                len++;
                                grew = true;
                                break;
                            }
                        }
                    }
                    for (bool grew = true; grew && len < kMaxRun;) { // (forward)
                        grew = false;
                        for (size_t k = 0; k < m_staged.size(); k++) {
                            if (m_staged[k].state == 1 && m_staged[k].page == static_cast<int64_t>(start + len)) {
                                slot[len++] = static_cast<int>(k);
                                grew = true;
                                break;
                            }
                        }
                    }
                }
                LWP_MutexUnlock(m_mx);
                if (!len || m_quit) {
                    break;
                }
                const uint64_t first = start << m_shift;
                const size_t want = static_cast<size_t>(std::min<uint64_t>(static_cast<uint64_t>(len) << m_shift, m_size - first));
                uint8_t *into = len == 1 ? &m_stageBytes[static_cast<size_t>(slot[0]) * m_pageSize] : m_runBuf.data();
                LWP_MutexLock(m_io);
                const bool ok = m_read(first, into, want);
                LWP_MutexUnlock(m_io);
                LWP_MutexLock(m_mx);
                for (int j = 0; j < len; j++) {
                    Staged &st = m_staged[slot[j]];
                    if (ok && len > 1) {
                        const size_t off = static_cast<size_t>(j) << m_shift;
                        if (off < want) {
                            memcpy(&m_stageBytes[static_cast<size_t>(slot[j]) * m_pageSize], into + off, std::min(m_pageSize, want - off));
                        }
                    }
                    st.state = ok ? 2 : 0;
                    if (!ok) {
                        st.page = -1;
                    }
                    aheadReads++;
                }
                if (len > 1) {
                    aheadMerged += static_cast<uint64_t>(len - 1);
                }
                LWP_MutexUnlock(m_mx);
            }
        }
    }
#endif

    Read m_read;
    uint64_t m_size;
    unsigned m_shift;
    size_t m_pageSize;
    std::vector<int> m_slotOf;     // the slot each page is in, or -1
    std::vector<uint8_t> m_page;   // the slots' bytes
    std::vector<uint64_t> m_stamp; // when each slot was last used
    std::vector<int64_t> m_which;  // the page each slot has, or -1
    uint64_t m_clock = 0;
    uint64_t m_lastPage = ~0ull;
    const uint8_t *m_lastPtr = nullptr;
#ifdef PAGEDFILE_AHEAD
    static constexpr int kMaxRun = 4; // (4 pages, 64 KB, in one read at most: a 64 KB buffer for each streamed file)
    std::vector<uint8_t> m_stageBytes;
    std::vector<uint8_t> m_runBuf;
    std::vector<Staged> m_staged;
    mutex_t m_io = LWP_MUTEX_NULL, m_mx = LWP_MUTEX_NULL;
    sem_t m_sem = LWP_SEM_NULL;
    lwp_t m_thr = LWP_THREAD_NULL;
    volatile bool m_quit = false;
    bool m_ahead = false;
    int m_aheadPages = 0;
    unsigned m_stageHand = 0;
#endif
};

} // namespace cps2recomp
