module

@[expose] public section

namespace Styx

abbrev Decoded (α : Type) := Except String (α × List UInt8)

class WireCodec (α : Type) where
  encode : α → List UInt8
  decode : List UInt8 → Decoded α
  roundtrip : ∀ (x : α) (rest : List UInt8), decode (encode x ++ rest) = .ok (x, rest)

namespace WireCodec

attribute [simp] roundtrip

@[inline] def bindDec {α β : Type} (r : Decoded α) (k : α → List UInt8 → Decoded β) : Decoded β :=
  match r with
  | .ok (a, rest) => k a rest
  | .error e => .error e

@[simp] theorem bindDec_ok {α β : Type} (a : α) (rest : List UInt8) (k : α → List UInt8 → Decoded β) :
    bindDec (.ok (a, rest)) k = k a rest := rfl

def decodeAll {α : Type} [WireCodec α] (bs : List UInt8) : Except String α :=
  match decode bs with
  | .ok (x, []) => .ok x
  | .ok (_, _ :: _) => .error "trailing bytes"
  | .error e => .error e

theorem decodeAll_encode {α : Type} [WireCodec α] (x : α) : decodeAll (encode x) = .ok x := by
  have h := roundtrip x []
  rw [List.append_nil] at h
  simp [decodeAll, h]

def encodeBytes {α : Type} [WireCodec α] (x : α) : ByteArray := ⟨(encode x).toArray⟩

def decodeBytes {α : Type} [WireCodec α] (b : ByteArray) : Except String α := decodeAll b.data.toList

theorem decodeBytes_encodeBytes {α : Type} [WireCodec α] (x : α) :
    decodeBytes (encodeBytes x) = .ok x := by
  simp [decodeBytes, encodeBytes, decodeAll_encode]

def reencode (α : Type) [WireCodec α] (bs : List UInt8) : Option (List UInt8) :=
  match decodeAll (α := α) bs with
  | .ok x => some (encode x)
  | .error _ => none

def encodeLE : Nat → Nat → List UInt8
  | 0, _ => []
  | k + 1, n => UInt8.ofNat (n % 256) :: encodeLE k (n / 256)

def decodeLE : Nat → List UInt8 → Decoded Nat
  | 0, rest => .ok (0, rest)
  | _ + 1, [] => .error "unexpected end of input"
  | k + 1, b :: bs => bindDec (decodeLE k bs) fun hi rest => .ok (b.toNat + 256 * hi, rest)

theorem decodeLE_encodeLE (k n : Nat) (rest : List UInt8) (h : n < 256 ^ k) :
    decodeLE k (encodeLE k n ++ rest) = .ok (n, rest) := by
  induction k generalizing n with
  | zero => simp [decodeLE, encodeLE] at h ⊢; omega
  | succ k ih =>
    have hk : n / 256 < 256 ^ k := by rw [Nat.pow_succ] at h; omega
    simp only [encodeLE, List.cons_append, decodeLE, ih _ hk, bindDec_ok]
    have : (UInt8.ofNat (n % 256)).toNat = n % 256 := by simp
    rw [this]; congr; omega

def decodeTag (bs : List UInt8) : Decoded UInt8 :=
  match bs with
  | [] => .error "unexpected end of input"
  | b :: rest => .ok (b, rest)

@[simp] theorem decodeTag_cons (b : UInt8) (rest : List UInt8) : decodeTag (b :: rest) = .ok (b, rest) := rfl

def chunkMax : Nat := 0xFFFFFFFF

theorem chunkMax_lt : chunkMax < 256 ^ 4 := by decide

def encodeSeq {α : Type} (f : α → List UInt8) (xs : List α) : List UInt8 :=
  if xs.length < chunkMax then encodeLE 4 xs.length ++ xs.flatMap f
  else encodeLE 4 chunkMax ++ ((xs.take chunkMax).flatMap f ++ encodeSeq f (xs.drop chunkMax))
termination_by xs.length
decreasing_by simp [chunkMax] at *; omega

def decodeN {α : Type} (d : List UInt8 → Decoded α) : Nat → List UInt8 → Decoded (List α)
  | 0, bs => .ok ([], bs)
  | n + 1, bs => bindDec (d bs) fun x rest => bindDec (decodeN d n rest) fun xs rest => .ok (x :: xs, rest)

def decodeSeqAux {α : Type} (d : List UInt8 → Decoded α) : Nat → List UInt8 → Decoded (List α)
  | 0, _ => .error "sequence chunks exceed input"
  | fuel + 1, bs => bindDec (decodeLE 4 bs) fun n rest => bindDec (decodeN d n rest) fun xs rest =>
      if n = chunkMax then bindDec (decodeSeqAux d fuel rest) fun ys rest => .ok (xs ++ ys, rest)
      else .ok (xs, rest)

def decodeSeq {α : Type} (d : List UInt8 → Decoded α) (bs : List UInt8) : Decoded (List α) :=
  decodeSeqAux d (bs.length + 1) bs

theorem decodeN_flatMap {α : Type} (f : α → List UInt8) (d : List UInt8 → Decoded α)
    (h : ∀ x rest, d (f x ++ rest) = .ok (x, rest)) (xs : List α) (rest : List UInt8) :
    decodeN d xs.length (xs.flatMap f ++ rest) = .ok (xs, rest) := by
  induction xs with
  | nil => rfl
  | cons x xs ih => simp [decodeN, List.append_assoc, h, ih]

theorem length_div_le_encodeSeq {α : Type} (f : α → List UInt8) (xs : List α) :
    xs.length / chunkMax ≤ (encodeSeq f xs).length := by
  induction h : xs.length using Nat.strongRecOn generalizing xs with
  | ind n ih =>
    subst h
    rw [encodeSeq]
    split
    · next hlt => rw [Nat.div_eq_of_lt hlt]; exact Nat.zero_le _
    · next hge =>
      have hd := Nat.div_eq_sub_div (b := chunkMax) (a := xs.length) (by decide) (by omega)
      have := ih _ (by simp [List.length_drop, chunkMax] at *; omega) (xs := xs.drop chunkMax) rfl
      simp only [List.length_append, List.length_drop] at this ⊢
      have h4 : (encodeLE 4 chunkMax).length = 4 := rfl
      omega

theorem decodeSeqAux_encodeSeq {α : Type} (f : α → List UInt8) (d : List UInt8 → Decoded α)
    (h : ∀ x rest, d (f x ++ rest) = .ok (x, rest)) (fuel : Nat) (xs : List α) (rest : List UInt8)
    (hf : xs.length / chunkMax < fuel) :
    decodeSeqAux d fuel (encodeSeq f xs ++ rest) = .ok (xs, rest) := by
  induction fuel generalizing xs with
  | zero => exact absurd hf (Nat.not_lt_zero _)
  | succ fuel ih =>
    rw [encodeSeq]
    split
    · next hlt =>
      have hne : xs.length ≠ chunkMax := by omega
      simp [decodeSeqAux, List.append_assoc, decodeLE_encodeLE 4 _ _ (Nat.lt_trans hlt chunkMax_lt),
        decodeN_flatMap f d h, hne]
    · next hge =>
      have hlen : (xs.take chunkMax).length = chunkMax := by simp; omega
      have hd : (xs.drop chunkMax).length / chunkMax < fuel := by
        have hd := Nat.div_eq_sub_div (b := chunkMax) (a := xs.length) (by decide) (by omega)
        simp only [List.length_drop]
        omega
      have := decodeN_flatMap f d h (xs.take chunkMax) (encodeSeq f (xs.drop chunkMax) ++ rest)
      rw [hlen] at this
      simp [decodeSeqAux, List.append_assoc, decodeLE_encodeLE 4 _ _ chunkMax_lt, this, ih _ hd]

theorem decodeSeq_encodeSeq {α : Type} (f : α → List UInt8) (d : List UInt8 → Decoded α)
    (h : ∀ x rest, d (f x ++ rest) = .ok (x, rest)) (xs : List α) (rest : List UInt8) :
    decodeSeq d (encodeSeq f xs ++ rest) = .ok (xs, rest) := by
  apply decodeSeqAux_encodeSeq f d h
  have := length_div_le_encodeSeq f xs
  simp only [List.length_append]
  omega

end WireCodec

open WireCodec

instance : WireCodec Unit where
  encode _ := []
  decode bs := .ok ((), bs)
  roundtrip _ _ := rfl

instance : WireCodec Bool where
  encode b := [if b then 1 else 0]
  decode bs := bindDec (decodeTag bs) fun t rest =>
    if t = 0 then .ok (false, rest) else if t = 1 then .ok (true, rest)
    else .error s!"invalid Bool tag: {t}"
  roundtrip b _ := by cases b <;> simp

instance : WireCodec UInt8 where
  encode v := encodeLE 1 v.toNat
  decode bs := bindDec (decodeLE 1 bs) fun n rest => .ok (UInt8.ofNat n, rest)
  roundtrip v rest := by simp [decodeLE_encodeLE 1 v.toNat rest v.toNat_lt]

instance : WireCodec UInt16 where
  encode v := encodeLE 2 v.toNat
  decode bs := bindDec (decodeLE 2 bs) fun n rest => .ok (UInt16.ofNat n, rest)
  roundtrip v rest := by simp [decodeLE_encodeLE 2 v.toNat rest v.toNat_lt]

instance : WireCodec UInt32 where
  encode v := encodeLE 4 v.toNat
  decode bs := bindDec (decodeLE 4 bs) fun n rest => .ok (UInt32.ofNat n, rest)
  roundtrip v rest := by simp [decodeLE_encodeLE 4 v.toNat rest v.toNat_lt]

instance : WireCodec UInt64 where
  encode v := encodeLE 8 v.toNat
  decode bs := bindDec (decodeLE 8 bs) fun n rest => .ok (UInt64.ofNat n, rest)
  roundtrip v rest := by simp [decodeLE_encodeLE 8 v.toNat rest v.toNat_lt]

instance : WireCodec Int8 where
  encode v := encode v.toUInt8
  decode bs := bindDec (decode (α := UInt8) bs) fun u rest => .ok (u.toInt8, rest)
  roundtrip v rest := by simp

instance : WireCodec Int16 where
  encode v := encode v.toUInt16
  decode bs := bindDec (decode (α := UInt16) bs) fun u rest => .ok (u.toInt16, rest)
  roundtrip v rest := by simp

instance : WireCodec Int32 where
  encode v := encode v.toUInt32
  decode bs := bindDec (decode (α := UInt32) bs) fun u rest => .ok (u.toInt32, rest)
  roundtrip v rest := by simp

instance : WireCodec Int64 where
  encode v := encode v.toUInt64
  decode bs := bindDec (decode (α := UInt64) bs) fun u rest => .ok (u.toInt64, rest)
  roundtrip v rest := by simp

instance {α : Type} [WireCodec α] : WireCodec (Option α) where
  encode
    | none => [0]
    | some x => 1 :: encode x
  decode bs := bindDec (decodeTag bs) fun t rest =>
    if t = 0 then .ok (none, rest)
    else if t = 1 then bindDec (decode rest) fun x rest => .ok (some x, rest)
    else .error s!"invalid Option tag: {t}"
  roundtrip x rest := by cases x <;> simp

instance {ε α : Type} [WireCodec ε] [WireCodec α] : WireCodec (Except ε α) where
  encode
    | .ok x => 0 :: encode x
    | .error e => 1 :: encode e
  decode bs := bindDec (decodeTag bs) fun t rest =>
    if t = 0 then bindDec (decode rest) fun x rest => .ok (.ok x, rest)
    else if t = 1 then bindDec (decode rest) fun e rest => .ok (.error e, rest)
    else .error s!"invalid Except tag: {t}"
  roundtrip x rest := by cases x <;> simp

instance {α : Type} [WireCodec α] : WireCodec (List α) where
  encode := encodeSeq encode
  decode := decodeSeq decode
  roundtrip := decodeSeq_encodeSeq encode decode roundtrip

instance {α : Type} [WireCodec α] : WireCodec (Array α) where
  encode xs := encode xs.toList
  decode bs := bindDec (decode (α := List α) bs) fun xs rest => .ok (xs.toArray, rest)
  roundtrip xs rest := by simp

instance : WireCodec ByteArray where
  encode b := encode b.data
  decode bs := bindDec (decode (α := Array UInt8) bs) fun xs rest => .ok (⟨xs⟩, rest)
  roundtrip b rest := by simp

instance : Repr ByteArray where
  reprPrec b p := Repr.addAppParen ("ByteArray.mk " ++ reprArg b.data) p

instance : WireCodec String where
  encode s := encode s.toUTF8
  decode bs := bindDec (decode (α := ByteArray) bs) fun b rest =>
    match String.fromUTF8? b with
    | some s => .ok (s, rest)
    | none => .error "invalid UTF-8"
  roundtrip s rest := by
    have : String.fromUTF8? s.toByteArray = some s := by
      simp [String.fromUTF8?, s.isValidUTF8]
    simp [this]

end Styx
