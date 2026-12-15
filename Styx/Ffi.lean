module

public import Styx.Oracle
public import Styx.RingBuffer
public import Styx.OrderBook
public import Styx.Allocator
public import Styx.Inbox
public import Styx.Upstream.SpscQueue
public import Styx.Upstream.LruCache
public import Styx.Upstream.MpmcQueue
public import Styx.Upstream.ReaderWriterQueue
meta import Styx.OracleCmd

@[expose] public section

namespace Styx.Ffi

styx_oracle ring_buffer := RingBuffer.spec
styx_oracle order_book := OrderBook.spec
styx_oracle allocator := Allocator.spec
styx_oracle inbox := Inbox.spec
styx_oracle spsc_queue := Upstream.SpscQueue.spec
styx_oracle lru_cache := Upstream.LruCache.spec
styx_oracle mpmc_queue := Upstream.MpmcQueue.spec
styx_oracle reader_writer_queue := Upstream.ReaderWriterQueue.spec

end Styx.Ffi
