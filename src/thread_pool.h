#pragma once

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <future>
#include <latch>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#if defined( __has_feature )
#if __has_feature( thread_sanitizer )
#include <sanitizer/tsan_interface.h>
#define CATA_TSAN_LATCH( operation, latch ) __tsan_##operation( &( latch ) )
#endif
#endif
#if !defined( CATA_TSAN_LATCH )
#define CATA_TSAN_LATCH( operation, latch ) static_cast<void>( 0 )
#endif

/// ThreadSanitizer does not see the acquire of std::latch::wait: libstdc++ 16 may return a counter that
/// its own, uninstrumented code read while it spun. It then reports every value a parallel loop hands back
/// as a race. CATA_TSAN_LATCH states the order that the latch already gives, and hides no other access.

/**
 * Persistent thread pool for parallelizing game work.
 *
 * Workers are sized to hardware_concurrency() - 1 so the main thread
 * retains one core for the SDL event loop and game logic.
 *
 * Constraints (must not be violated by submitted work):
 *  - No worker thread may call any Lua API (Lua 5.3 is not reentrant).
 *  - No worker thread may call any SDL rendering API (SDL renderer is single-threaded).
 *
 * Threading boundaries for game systems:
 *
 *   cache_reference<T> — reference_map is guarded by reference_map_mutex_ (std::mutex).
 *     Construction and destruction of cache_reference objects is safe from worker threads.
 *
 *   safe_reference<T>  — records_mutex guards the lists of records, but not a record. An object and
 *     its references belong to one thread at a time.
 *     cata_arena serializes its own mark_destroyed()/mark_deallocated() calls.
 *
 *   cata_arena<T>      — pending_deletion is mutex-protected.
 *     mark_for_destruction() can overlap cleanup(), which drains outside the lock.
 *
 * In practice:
 *   • Submaps must not be destroyed on worker threads.
 *   • Submap deserialisation IS safe from workers because
 *     active_item_cache constructs cache_reference objects, which are now mutex-guarded.
 *   • mapbuffer::save() serialisation IS safe from workers: safe_reference::serialize() only
 *     writes to next_id (atomic) and to per-item records that are never shared across omts.
 *   • overmapbuffer::add_note() IS safe from generation workers: a note change acquires the lock of
 *     overmap_notes after get_om_global() returns. overmapbuffer::add_extra() is main-thread-only,
 *     and a map job leaves its extras in its outbox.
 *   • Auto-note discovery (auto_note_settings) is main-thread-only and is deferred by map jobs.
 *   • People, missions, artifact types and the liquid of tanks are main-thread-only. A map job that
 *     reaches them stops at require_game_thread(), and the main thread makes the square.
 */
class cata_thread_pool
{
    public:
        explicit cata_thread_pool( unsigned int num_workers );
        ~cata_thread_pool();

        cata_thread_pool( const cata_thread_pool & ) = delete;
        cata_thread_pool &operator=( const cata_thread_pool & ) = delete;

        unsigned int num_workers() const {
            return static_cast<unsigned int>( workers_.size() );
        }

        size_t queue_size() const {
            std::lock_guard<std::mutex> lk( mutex_ );
            return queue_.size();
        }

        /** Enqueue a callable for execution on a worker thread. It sees the calendar::turn of now. */
        void submit( std::function<void()> task );

        /**
         * Enqueue a callable that returns a value and get a future for its result.
         *
         * std::packaged_task is move-only, so it is wrapped in a shared_ptr to satisfy
         * the copyability requirement of std::function<void()>.
         *
         * Usage:
         *   std::future<int> f = pool.submit_returning( []() { return 42; } );
         *   int result = f.get();
         */
        template<typename F, typename... Args>
        auto submit_returning( F &&f, Args &&...args )
        -> std::future<std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>> {
            using R = std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>;
            auto task = std::make_shared<std::packaged_task<R()>>(
                            std::bind( std::forward<F>( f ), std::forward<Args>( args )... )
                        );
            std::future<R> fut = task->get_future();
            if( num_workers() == 0 ) {
                // Single-core fallback: execute synchronously on the calling thread
                // to avoid enqueuing work that would never be processed by a worker.
                ( *task )();
            } else {
                submit( [task]() {
                    ( *task )();
                } );
            }
            return fut;
        }

    private:
        void worker_loop();

        std::vector<std::thread> workers_;
        std::deque<std::function<void()>> queue_;
        mutable std::mutex mutex_;
        std::condition_variable cv_;
        bool stop_ = false;
};

/** Returns the process-lifetime thread pool (lazy-initialized, thread-safe). */
cata_thread_pool &get_thread_pool();

/**
 * Returns true when the calling thread is a pool worker thread.
 *
 * Use this to guard main-thread-only APIs (Lua, SDL) that must not be called
 * from worker threads.  Set via a thread_local flag in worker_loop().
 */
bool is_pool_worker_thread();

/**
 * Submit a range of work items and block until all complete.
 *
 * Divides [begin, end) into up to num_workers sub-ranges and dispatches each
 * to a worker thread, then blocks until all workers have returned.
 *
 * Falls through to a direct serial loop when:
 *   - n <= 1 (trivial range, avoid dispatch overhead), or
 *   - num_workers == 0 (single-core machine), or
 *   - the caller is a pool worker (nested dispatch could exhaust the pool).
 *
 * F must be callable as  void F(int index)
 */
template<typename F>
void parallel_for( int begin, int end, F &&f )
{
    const int n = end - begin;
    if( n <= 0 ) {
        return;
    }

    // Short-circuit: single item — run directly with no dispatch overhead.
    if( n == 1 ) {
        f( begin );
        return;
    }

    cata_thread_pool &pool = get_thread_pool();
    const int nw = static_cast<int>( pool.num_workers() );

    // Workers must not wait for nested tasks queued to their own saturated pool.
    if( nw == 0 || is_pool_worker_thread() ) {
        for( int i = begin; i < end; ++i ) {
            f( i );
        }
        return;
    }

    const int chunks = std::min( n, nw );
    std::latch latch( chunks );
    std::exception_ptr first_ex;
    std::mutex         ex_mutex;

    for( int c = 0; c < chunks; ++c ) {
        const int chunk_begin = begin + ( n * c / chunks );
        const int chunk_end   = begin + ( n * ( c + 1 ) / chunks );
        pool.submit( [&latch, &f, &first_ex, &ex_mutex, chunk_begin, chunk_end]() {
            try {
                for( int i = chunk_begin; i < chunk_end; ++i ) {
                    f( i );
                }
            } catch( ... ) {
                std::lock_guard<std::mutex> lock( ex_mutex );
                if( !first_ex ) {
                    first_ex = std::current_exception();
                }
            }
            CATA_TSAN_LATCH( release, latch );
            latch.count_down();
        } );
    }

    latch.wait();
    CATA_TSAN_LATCH( acquire, latch );
    if( first_ex ) {
        std::rethrow_exception( first_ex );
    }
}

/**
 * Like parallel_for, but dispatches one task per chunk_size indices rather
 * than dividing the range evenly by number of workers.  Useful when the
 * natural work unit has a known, fixed size.
 *
 * Falls through to a serial loop when nw == 0, num_chunks <= 1, or called by a pool worker.
 *
 * F must be callable as  void F(int index)
 */
template<typename F>
void parallel_for_chunked( int begin, int end, int chunk_size, F &&f )
{
    if( end <= begin || chunk_size <= 0 ) {
        return;
    }

    cata_thread_pool &pool = get_thread_pool();
    const int nw = static_cast<int>( pool.num_workers() );

    const int n = end - begin;
    const int num_chunks = ( n + chunk_size - 1 ) / chunk_size;

    if( nw == 0 || num_chunks <= 1 || is_pool_worker_thread() ) {
        for( int i = begin; i < end; ++i ) {
            f( i );
        }
        return;
    }

    std::latch latch( num_chunks );
    std::exception_ptr first_ex;
    std::mutex         ex_mutex;

    for( int c = 0; c < num_chunks; ++c ) {
        const int chunk_begin = begin + c * chunk_size;
        const int chunk_end   = std::min( chunk_begin + chunk_size, end );
        pool.submit( [&latch, &f, &first_ex, &ex_mutex, chunk_begin, chunk_end]() {
            try {
                for( int i = chunk_begin; i < chunk_end; ++i ) {
                    f( i );
                }
            } catch( ... ) {
                std::lock_guard<std::mutex> lock( ex_mutex );
                if( !first_ex ) {
                    first_ex = std::current_exception();
                }
            }
            CATA_TSAN_LATCH( release, latch );
            latch.count_down();
        } );
    }

    latch.wait();
    CATA_TSAN_LATCH( acquire, latch );
    if( first_ex ) {
        std::rethrow_exception( first_ex );
    }
}
