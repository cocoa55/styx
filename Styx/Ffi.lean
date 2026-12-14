module

public import Styx.Oracle
public import Styx.RingBuffer
public import Styx.OrderBook
public import Styx.Allocator
public import Styx.Inbox
public import Styx.Upstream.SpscQueue
public import Styx.Upstream.LruCache
meta import Styx.OracleCmd

@[expose] public section

namespace Styx.Ffi

styx_oracle ring_buffer := RingBuffer.spec
styx_oracle order_book := OrderBook.spec
styx_oracle allocator := Allocator.spec
styx_oracle inbox := Inbox.spec
styx_oracle spsc_queue := Upstream.SpscQueue.spec
styx_oracle lru_cache := Upstream.LruCache.spec

end Styx.Ffi
