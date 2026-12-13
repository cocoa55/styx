module

public import Styx.Oracle
public import Styx.RingBuffer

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

end Styx.Ffi
