// linux-amdnr (src/core/runtime_split.inc, put here by CMakeLists.txt): the network in parts without motion vectors.
// The first part goes into `cmd`, the others into split.second, split.next->second ..; the write-back into the last one.
// They must run next on this runtime, in order.
std::vector<uint32_t> Runtime::split_points() const {
    const auto& s = impl_->session;
    std::vector<uint32_t> at;
    for (size_t i = 1; i < s.steps.size(); ++i)
        if (!(i - 1 < s.runner.no_barrier_after.size() && s.runner.no_barrier_after[i - 1])) at.push_back(uint32_t(i));
    return at;
}
// Every part in a command buffer of its own, each cut at a split point and after the one before
static void check_split(VkCommandBuffer cmd, const Controls& c, NetworkSplit& split, const std::vector<uint32_t>& at) {
    uint32_t after = 0; bool ok = c.enabled && c.apply_model;
    for (NetworkSplit* s = &split; s; s = s->next) {
        ok = ok && s->second && s->second != cmd && s->before_step > after && std::find(at.begin(), at.end(), s->before_step) != at.end();
        for (NetworkSplit* o = s->next; o; o = o->next) ok = ok && o->second != s->second;
        after = s->actual_before_step = s->before_step;
    }
    if (!ok) throw std::invalid_argument("invalid split NR command buffers, controls or cut");
}
RecordResult Runtime::record_split(VkCommandBuffer cmd, const ColourFrame& frame, const Controls& c, NetworkSplit& split) {
    check_split(cmd, c, split, split_points());
    return record_all(cmd, frame, c, nullptr, nullptr, nullptr, nullptr, &split).frame;
}
