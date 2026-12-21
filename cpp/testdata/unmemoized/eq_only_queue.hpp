#pragma once

#include "eq_only_queue_contract.hpp"
#include "queue_impl.hpp"

namespace styx_test {

struct EqOnlyQueueTypes {
  using Config = styx::eq_only_queue::spec::Config;
  using Op = styx::eq_only_queue::spec::Op;
  using Response = styx::eq_only_queue::spec::Response;
  using Observable = styx::eq_only_queue::spec::Observable;
  using InitError = styx::eq_only_queue::spec::InitError;
  using OpTryPush = styx::eq_only_queue::OpTryPush;
  using OpTryPop = styx::eq_only_queue::OpTryPop;
  using ReplyAccepted = styx::eq_only_queue::ReplyAccepted;
  using ReplyItem = styx::eq_only_queue::ReplyItem;
};

using EqOnlyQueue = ConcurrentQueue<EqOnlyQueueTypes>;

static_assert(styx::eq_only_queue::Implementation<EqOnlyQueue>);

}
