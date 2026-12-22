// linux-amdnr (src/core/runtime_split.inc, put here by CMakeLists.txt): the network in two parts without motion vectors.
// The first part goes into `cmd`, the rest and the write-back into split.second, which must run next on this runtime.
std::vector<uint32_t> Runtime::split_points() const {
    const auto& s = impl_->session;
    std::vector<uint32_t> at;
    for (size_t i = 1; i < s.steps.size(); ++i)
        if (!(i - 1 < s.runner.no_barrier_after.size() && s.runner.no_barrier_after[i - 1])) at.push_back(uint32_t(i));
    return at;
}
RecordResult Runtime::record_split(VkCommandBuffer cmd, const ColourFrame& frame, const Controls& c, NetworkSplit& split) {
    const auto at = split_points();
    if (!split.second || split.second == cmd || split.next || !c.enabled || !c.apply_model ||
        std::find(at.begin(), at.end(), split.before_step) == at.end())
        throw std::invalid_argument("invalid split NR command buffers, controls or cut");
    split.actual_before_step = split.before_step;
    return record_all(cmd, frame, c, nullptr, nullptr, nullptr, nullptr, &split).frame;
}
