import Styx
import Styx.Audit

#styx_audit Styx.RingBuffer.spec
#styx_audit Styx.OrderBook.spec
#styx_audit Styx.Allocator.spec
#styx_audit Styx.Upstream.MpmcQueue.spec
#styx_audit Styx.Upstream.ReaderWriterQueue.spec
#styx_audit Styx.RingBuffer.observe_faithful
#styx_audit Styx.Lcg.iter_add
#styx_audit Styx.WireCodec.decodeBytes_encodeBytes
#styx_audit Styx.RingBuffer.Op.wire_roundtrip
#styx_audit Styx.RingBuffer.Observable.wire_roundtrip

namespace StyxTest.AuditMutants

axiom bogus : False

theorem usesBogus : 1 = 2 := bogus.elim

partial def loop (n : Nat) : Nat := loop (n + 1)

def callsLoop (n : Nat) : Nat := loop n

unsafe def raw (n : Nat) : Nat := n

opaque hidden : Nat → Nat

def callsHidden (n : Nat) : Nat := hidden n

/-- error: styx audit failed: `StyxTest.AuditMutants.usesBogus` depends on disallowed axiom `StyxTest.AuditMutants.bogus` -/
#guard_msgs in #styx_audit usesBogus

/-- error: styx audit failed: `StyxTest.AuditMutants.callsLoop` reaches `StyxTest.AuditMutants.loop`, which is partial -/
#guard_msgs in #styx_audit callsLoop

/-- error: styx audit failed: `StyxTest.AuditMutants.raw` reaches `StyxTest.AuditMutants.raw`, which is unsafe -/
#guard_msgs in #styx_audit raw

/-- error: styx audit failed: `StyxTest.AuditMutants.callsHidden` reaches `StyxTest.AuditMutants.hidden`, which is opaque -/
#guard_msgs in #styx_audit callsHidden

end StyxTest.AuditMutants
