#include "yagkp/metrics.hpp"

#include <algorithm>

namespace yagkp::PartitionMetrics {
	namespace {
		template <typename Labels>
		int_t EdgeCut(const UndirectedGraph& graph, const Labels& partition) {
			int_t cut = 0;
			for (int_t v = 0; v < graph.n; ++v) {
				for (auto [u, w]: graph[v]) {
					if (v < u && partition[v] != partition[u]) {
						cut += w;
					}
				}
			}
			return cut;
		}
	} // namespace

	int_t GetEdgeCut(const UndirectedGraph& graph, const Partition& partition) {
		return EdgeCut(graph, partition);
	}

	int_t GetEdgeCut(const UndirectedGraph& graph, const Bisection& partition) {
		return EdgeCut(graph, partition);
	}

	fp_t GetImbalance(const UndirectedGraph& graph, const int_t k, const Partition& partition) {
		const fp_t largest = GetMaxPartWeight(graph, k, partition);
		return (largest / graph.total_vertex_weight - 1.0 / k) * k;
	}

	int_t GetMaxPartWeight(
	    const UndirectedGraph& graph,
	    const int_t k,
	    const Partition& partition
	) {
		vector<int_t> weights(k, 0);
		for (int_t v = 0; v < graph.n; ++v) {
			weights[partition[v]] += graph.vertex_weights[v];
		}
		return *std::max_element(weights.begin(), weights.end());
	}
} // namespace yagkp::PartitionMetrics
