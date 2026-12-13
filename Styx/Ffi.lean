module

public import Styx.Oracle
public import Styx.RingBuffer
public import Styx.OrderBook

@[expose] public section

namespace Styx.Ffi

@[export styx_lean_ring_buffer_init]
def ringBufferInit (cfg : ByteArray) : Oracle.InitResult RingBuffer.State :=
  Oracle.init RingBuffer.spec cfg

@[export styx_lean_ring_buffer_step]
def ringBufferStep (s : RingBuffer.State) (op : ByteArray) : Option (RingBuffer.State × ByteArray) :=
  Oracle.step RingBuffer.spec s op

@[export styx_lean_ring_buffer_observe]
def ringBufferObserve (s : RingBuffer.State) : ByteArray :=
  Oracle.observe RingBuffer.spec s

@[export styx_lean_order_book_init]
def orderBookInit (cfg : ByteArray) : Oracle.InitResult OrderBook.State :=
  Oracle.init OrderBook.spec cfg

@[export styx_lean_order_book_step]
def orderBookStep (s : OrderBook.State) (op : ByteArray) : Option (OrderBook.State × ByteArray) :=
  Oracle.step OrderBook.spec s op

@[export styx_lean_order_book_observe]
def orderBookObserve (s : OrderBook.State) : ByteArray :=
  Oracle.observe OrderBook.spec s

end Styx.Ffi
