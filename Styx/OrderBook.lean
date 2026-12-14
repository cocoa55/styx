module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace Styx.OrderBook

inductive Side where
  | buy
  | sell
  deriving Repr, BEq, DecidableEq, WireCodec

inductive BookError where
  | zeroQuantity
  | invalidPrice
  | duplicateId
  | unknownId
  | bookFull
  deriving Repr, BEq, DecidableEq, WireCodec

inductive InitError where
  | zeroCapacity
  deriving Repr, BEq, DecidableEq, WireCodec

structure Config where
  maxOrders : UInt32
  deriving Repr, BEq, DecidableEq, WireCodec

inductive Op where
  | limit (id : UInt64) (side : Side) (price : Int64) (qty : UInt32)
  | market (side : Side) (qty : UInt32)
  | cancel (id : UInt64)
  deriving Repr, BEq, DecidableEq, WireCodec

inductive Report where
  | executed (filled : UInt64) (fills : UInt64) (lastPrice : Option Int64) (rested : UInt32)
  | canceled (qty : UInt32)
  deriving Repr, BEq, DecidableEq, WireCodec

structure Level where
  price : Int64
  qty : UInt64
  deriving Repr, BEq, DecidableEq, WireCodec

structure Observable where
  orders : UInt64
  bestBid : Option Level
  bestAsk : Option Level
  deriving Repr, BEq, DecidableEq, WireCodec

structure Order where
  id : UInt64
  price : Int64
  qty : UInt32
  deriving Repr, BEq, DecidableEq, Hashable

structure State where
  maxOrders : UInt32
  bids : List Order
  asks : List Order
  deriving Repr, BEq, Hashable

structure Sweep where
  book : List Order
  filled : Nat
  fills : Nat
  last : Option Int64

def sweep (crosses : Int64 → Bool) (qty : Nat) : List Order → Sweep
  | [] => ⟨[], 0, 0, none⟩
  | o :: os =>
    if qty = 0 ∨ !crosses o.price then ⟨o :: os, 0, 0, none⟩
    else if o.qty.toNat ≤ qty then
      let r := sweep crosses (qty - o.qty.toNat) os
      ⟨r.book, o.qty.toNat + r.filled, r.fills + 1, r.last.orElse fun _ => some o.price⟩
    else ⟨{ o with qty := o.qty - UInt32.ofNat qty } :: os, qty, 1, some o.price⟩

def insertBy (before : Int64 → Int64 → Bool) (o : Order) : List Order → List Order
  | [] => [o]
  | x :: xs => if before o.price x.price then o :: x :: xs else x :: insertBy before o xs

def removeId (id : UInt64) : List Order → Option (Order × List Order)
  | [] => none
  | o :: os =>
    if o.id = id then some (o, os)
    else (removeId id os).map fun (x, r) => (x, o :: r)

def levelOf : List Order → Option Level
  | [] => none
  | o :: os =>
    let total := (o :: os).filter (·.price == o.price) |>.foldl (fun acc x => acc + x.qty.toNat) 0
    some { price := o.price, qty := total.toUInt64 }

def init (c : Config) : Except InitError State :=
  if c.maxOrders = 0 then .error .zeroCapacity
  else .ok { maxOrders := c.maxOrders, bids := [], asks := [] }

def executed (r : Sweep) (rested : Nat) : Except BookError Report :=
  .ok (.executed r.filled.toUInt64 r.fills.toUInt64 r.last rested.toUInt32)

def step (s : State) (op : Op) : State × Except BookError Report :=
  match op with
  | .limit id side price qty =>
    if qty = 0 then (s, .error .zeroQuantity)
    else if price ≤ 0 then (s, .error .invalidPrice)
    else if (s.bids ++ s.asks).any (·.id == id) then (s, .error .duplicateId)
    else if s.maxOrders.toNat ≤ s.bids.length + s.asks.length then (s, .error .bookFull)
    else
      match side with
      | .buy =>
        let r := sweep (fun p => p ≤ price) qty.toNat s.asks
        let rest := qty.toNat - r.filled
        let bids := if rest = 0 then s.bids
          else insertBy (fun a b => a > b) ⟨id, price, UInt32.ofNat rest⟩ s.bids
        ({ s with asks := r.book, bids }, executed r rest)
      | .sell =>
        let r := sweep (fun p => price ≤ p) qty.toNat s.bids
        let rest := qty.toNat - r.filled
        let asks := if rest = 0 then s.asks
          else insertBy (fun a b => a < b) ⟨id, price, UInt32.ofNat rest⟩ s.asks
        ({ s with bids := r.book, asks }, executed r rest)
  | .market side qty =>
    if qty = 0 then (s, .error .zeroQuantity)
    else
      match side with
      | .buy =>
        let r := sweep (fun _ => true) qty.toNat s.asks
        ({ s with asks := r.book }, executed r 0)
      | .sell =>
        let r := sweep (fun _ => true) qty.toNat s.bids
        ({ s with bids := r.book }, executed r 0)
  | .cancel id =>
    match removeId id s.bids with
    | some (o, bids) => ({ s with bids }, .ok (.canceled o.qty))
    | none =>
      match removeId id s.asks with
      | some (o, asks) => ({ s with asks }, .ok (.canceled o.qty))
      | none => (s, .error .unknownId)

def observe (s : State) : Observable :=
  { orders := (s.bids.length + s.asks.length).toUInt64, bestBid := levelOf s.bids, bestAsk := levelOf s.asks }

def Good (o : Order) : Prop := 0 < o.qty ∧ 0 < o.price

def Invariant (s : State) : Prop :=
  0 < s.maxOrders ∧ s.bids.length + s.asks.length ≤ s.maxOrders.toNat ∧ ∀ o ∈ s.bids ++ s.asks, Good o

theorem sweep_length_le (c : Int64 → Bool) (q : Nat) (l : List Order) :
    (sweep c q l).book.length ≤ l.length := by
  induction l generalizing q with
  | nil => simp [sweep]
  | cons o os ih =>
    simp only [sweep]
    split
    · simp
    · split
      · have := ih (q - o.qty.toNat); simp; omega
      · simp

theorem sweep_filled_le (c : Int64 → Bool) (q : Nat) (l : List Order) : (sweep c q l).filled ≤ q := by
  induction l generalizing q with
  | nil => simp [sweep]
  | cons o os ih =>
    simp only [sweep]
    split
    · simp
    · split
      · have := ih (q - o.qty.toNat); simp; omega
      · simp

theorem sweep_good (c : Int64 → Bool) (q : Nat) (l : List Order) (h : ∀ o ∈ l, Good o) :
    ∀ o ∈ (sweep c q l).book, Good o := by
  induction l generalizing q with
  | nil => simp [sweep]
  | cons o os ih =>
    have hos : ∀ x ∈ os, Good x := fun x hx => h x (List.mem_cons_of_mem _ hx)
    have ho := h o List.mem_cons_self
    simp only [sweep]
    split
    · exact h
    · rename_i hq
      split
      · exact ih _ hos
      · rename_i hlt
        intro x hx
        simp only [List.mem_cons] at hx
        rcases hx with rfl | hx
        · refine ⟨?_, ho.2⟩
          have hq0 : q ≠ 0 := by intro hz; exact hq (Or.inl hz)
          have hlt' : q < o.qty.toNat := by omega
          have hsz : q < UInt32.size := by have := o.qty.toNat_lt; simp [UInt32.size]; omega
          have hle : UInt32.ofNat q ≤ o.qty := by
            rw [UInt32.le_iff_toNat_le, UInt32.toNat_ofNat_of_lt' hsz]; omega
          rw [UInt32.lt_iff_toNat_lt, UInt32.toNat_sub_of_le _ _ hle, UInt32.toNat_ofNat_of_lt' hsz]
          simp; omega
        · exact hos x hx

theorem insertBy_length (b : Int64 → Int64 → Bool) (o : Order) (l : List Order) :
    (insertBy b o l).length = l.length + 1 := by
  induction l with
  | nil => simp [insertBy]
  | cons x xs ih => simp only [insertBy]; split <;> simp [ih]

theorem insertBy_mem (b : Int64 → Int64 → Bool) (o : Order) (l : List Order) :
    ∀ x ∈ insertBy b o l, x = o ∨ x ∈ l := by
  induction l with
  | nil => simp [insertBy]
  | cons y ys ih =>
    simp only [insertBy]
    split
    · intro x hx; simp only [List.mem_cons] at hx ⊢; omega
    · intro x hx
      simp only [List.mem_cons] at hx
      rcases hx with rfl | hx
      · exact Or.inr List.mem_cons_self
      · rcases ih x hx with h | h
        · exact Or.inl h
        · exact Or.inr (List.mem_cons_of_mem _ h)

theorem removeId_spec (id : UInt64) (l : List Order) (o : Order) (r : List Order)
    (h : removeId id l = some (o, r)) : r.length + 1 = l.length ∧ ∀ x ∈ r, x ∈ l := by
  induction l generalizing o r with
  | nil => simp [removeId] at h
  | cons y ys ih =>
    simp only [removeId] at h
    split at h
    · cases h; exact ⟨by simp, fun x hx => List.mem_cons_of_mem _ hx⟩
    · cases hr : removeId id ys with
      | none => simp [hr] at h
      | some p =>
        obtain ⟨o', r'⟩ := p
        simp [hr] at h
        obtain ⟨rfl, rfl⟩ := h
        obtain ⟨hl, hm⟩ := ih _ _ hr
        refine ⟨by simp; omega, ?_⟩
        intro x hx
        simp only [List.mem_cons] at hx ⊢
        rcases hx with rfl | hx
        · exact Or.inl rfl
        · exact Or.inr (hm x hx)

theorem rest_good (qty : UInt32) (filled : Nat) (price : Int64) (id : UInt64)
    (hp : ¬ price ≤ 0) (hr : ¬ qty.toNat - filled = 0) :
    Good ⟨id, price, UInt32.ofNat (qty.toNat - filled)⟩ := by
  have hsz : qty.toNat - filled < UInt32.size := by have := qty.toNat_lt; simp [UInt32.size]; omega
  refine ⟨?_, ?_⟩
  · rw [UInt32.lt_iff_toNat_lt, UInt32.toNat_ofNat_of_lt' hsz]; simp; omega
  · exact Int64.not_le.mp hp

theorem inv_init (c : Config) (s : State) (h : init c = .ok s) : Invariant s := by
  unfold init at h
  split at h
  · cases h
  · rename_i hne
    cases h
    refine ⟨?_, by simp, by simp⟩
    rw [UInt32.lt_iff_toNat_lt]
    have : c.maxOrders.toNat ≠ 0 := fun hz => hne (UInt32.toNat_inj.mp (by simpa using hz))
    simp; omega

theorem inv_step (s : State) (op : Op) (h : Invariant s) : Invariant (step s op).1 := by
  obtain ⟨hpos, hlen, hgood⟩ := h
  have hb : ∀ o ∈ s.bids, Good o := fun o ho => hgood o (List.mem_append_left _ ho)
  have ha : ∀ o ∈ s.asks, Good o := fun o ho => hgood o (List.mem_append_right _ ho)
  have joined : ∀ (bs as : List Order), (∀ o ∈ bs, Good o) → (∀ o ∈ as, Good o) → ∀ o ∈ bs ++ as, Good o := by
    intro bs as h1 h2 o ho
    rcases List.mem_append.mp ho with ho | ho
    · exact h1 o ho
    · exact h2 o ho
  cases op with
  | limit id side price qty =>
    simp only [step]
    split
    · exact ⟨hpos, hlen, hgood⟩
    split
    · exact ⟨hpos, hlen, hgood⟩
    rename_i hp
    split
    · exact ⟨hpos, hlen, hgood⟩
    split
    · exact ⟨hpos, hlen, hgood⟩
    rename_i hfull
    cases side with
    | buy =>
      simp only
      have hsl := sweep_length_le (fun p => decide (p ≤ price)) qty.toNat s.asks
      have hsg := sweep_good (fun p => decide (p ≤ price)) qty.toNat s.asks ha
      split
      · exact ⟨hpos, by simp; omega, joined _ _ hb hsg⟩
      · rename_i hr
        refine ⟨hpos, by simp [insertBy_length]; omega, joined _ _ ?_ hsg⟩
        intro x hx
        rcases insertBy_mem _ _ _ x hx with rfl | hx
        · exact rest_good qty _ price id hp hr
        · exact hb x hx
    | sell =>
      simp only
      have hsl := sweep_length_le (fun p => decide (price ≤ p)) qty.toNat s.bids
      have hsg := sweep_good (fun p => decide (price ≤ p)) qty.toNat s.bids hb
      split
      · exact ⟨hpos, by simp; omega, joined _ _ hsg ha⟩
      · rename_i hr
        refine ⟨hpos, by simp [insertBy_length]; omega, joined _ _ hsg ?_⟩
        intro x hx
        rcases insertBy_mem _ _ _ x hx with rfl | hx
        · exact rest_good qty _ price id hp hr
        · exact ha x hx
  | market side qty =>
    simp only [step]
    split
    · exact ⟨hpos, hlen, hgood⟩
    cases side with
    | buy =>
      have hsl := sweep_length_le (fun _ => true) qty.toNat s.asks
      exact ⟨hpos, by simp; omega, joined _ _ hb (sweep_good _ _ _ ha)⟩
    | sell =>
      have hsl := sweep_length_le (fun _ => true) qty.toNat s.bids
      exact ⟨hpos, by simp; omega, joined _ _ (sweep_good _ _ _ hb) ha⟩
  | cancel id =>
    simp only [step]
    split
    · rename_i o bids hrm
      obtain ⟨hl, hm⟩ := removeId_spec id s.bids o bids hrm
      exact ⟨hpos, by simp; omega, joined _ _ (fun x hx => hb x (hm x hx)) ha⟩
    · split
      · rename_i o asks hrm
        obtain ⟨hl, hm⟩ := removeId_spec id s.asks o asks hrm
        exact ⟨hpos, by simp; omega, joined _ _ hb (fun x hx => ha x (hm x hx))⟩
      · exact ⟨hpos, hlen, hgood⟩

theorem init_ok : ∃ c s, init c = .ok s :=
  ⟨{ maxOrders := 1 }, { maxOrders := 1, bids := [], asks := [] }, rfl⟩

def spec : StateMachineSpec Config State Op (Except BookError Report) Observable InitError where
  init := init
  step := step
  observe := observe
  Invariant := Invariant
  inv_init := inv_init
  inv_step := inv_step
  init_ok := init_ok

end Styx.OrderBook
