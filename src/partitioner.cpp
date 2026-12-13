#include "yagkp/partitioner.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

#include "yagkp/bipartitioner.hpp"
#include "yagkp/coarsening.hpp"
#include "yagkp/config.hpp"
#include "yagkp/metrics.hpp"
#include "yagkp/uncoarsening.hpp"

namespace yagkp::Partitioner {
	namespace {
		int_t GetHalfLimit(const fp_t W, const int_t M, const int_t part_k, const int_t k) {
			const fp_t levels       = std::ceil(std::log2(fp_t(k)));
			const fp_t level_factor = std::pow(fp_t(M) * fp_t(k) / W, 1.0 / levels);

			const int_t limit =
			    std::min(M * part_k, int_t(level_factor * W * fp_t(part_k) / fp_t(k)));
			return std::max(limit, int_t(std::ceil(W * fp_t(part_k) / fp_t(k))));
		}

		std::pair<vector<int_t>, vector<int_t>> SplitGraph(
		    const UndirectedGraph& graph,
		    const int_t k1,
		    const int_t k2,
		    const int_t M
		) {
			const int_t k  = k1 + k2;
			const int_t C1 = GetHalfLimit(graph.total_vertex_weight, M, k1, k);
			const int_t C2 = GetHalfLimit(graph.total_vertex_weight, M, k2, k);

			const vector<CoarseLevel> coarse_levels = Coarser::GetCoarseLevels(graph, k);
			const UndirectedGraph& coarsened_graph =
			    coarse_levels.empty() ? graph : coarse_levels.back().coarsened_graph;

			Bisection initial_partition =
			    Bipartitioner::GetGraphBipartition(coarsened_graph, C1, C2);
			const Bisection restored_partition = Uncoarser::RestorePartition(
			    graph,
			    coarse_levels,
			    std::move(initial_partition),
			    C1,
			    C2
			);

			vector<int_t> first;
			vector<int_t> second;
			for (int_t v = 0; v < graph.n; ++v) {
				if (restored_partition[v] == Part::First) {
					first.push_back(v);
				}
				else {
					second.push_back(v);
				}
			}
			return {std::move(first), std::move(second)};
		}

		Partition RecursivePartition(const UndirectedGraph& graph, int_t k, int_t M, int_t offset);

		void PartitionSubgraph(
		    const UndirectedGraph& graph,
		    const vector<int_t>& vertices,
		    const int_t k,
		    const int_t M,
		    const int_t offset,
		    Partition& partition
		) {
			if (k == 1) {
				for (int_t v: vertices) {
					partition[v] = offset;
				}
				return;
			}

			const UndirectedGraph subgraph = graph.selectSubgraph(vertices);
			const Partition labels         = RecursivePartition(subgraph, k, M, offset);
			for (int_t i = 0; i < subgraph.n; ++i) {
				partition[vertices[i]] = labels[i];
			}
		}

		Partition RecursivePartition(
		    const UndirectedGraph& graph,
		    const int_t k,
		    const int_t M,
		    const int_t offset
		) {
			const int_t k1                                       = k / 2;
			const int_t k2                                       = k - k1;
			const std::pair<vector<int_t>, vector<int_t>> halves = SplitGraph(graph, k1, k2, M);

			Partition partition(graph.n);

			[[maybe_unused]] const bool defer =
			    k1 > 1 && int_t(halves.first.size()) >= ProgramConfig::parallel_task_min_vertices;
#pragma omp task default(none) shared(graph, halves, partition)                                    \
    firstprivate(k1, M, offset) if (defer)
			PartitionSubgraph(graph, halves.first, k1, M, offset, partition);

			PartitionSubgraph(graph, halves.second, k2, M, offset + k1, partition);

#pragma omp taskwait
			return partition;
		}
	} // namespace

	Partition GetGraphKPartition(const UndirectedGraph& graph, const int_t k) {
		if (k < 1 || k > graph.n) {
			throw std::invalid_argument("number of parts must be between 1 and the number of vertices");
		}

		if (k == 1) {
			return Partition(graph.n, 0);
		}

		const int_t W = graph.total_vertex_weight;

		const int_t M = std::max(
		    int_t(fp_t(W) / fp_t(k) * (1.0 + ProgramConfig::imbalance) + ProgramConfig::EPS),
		    (W + k - 1) / k
		);

		const int_t runs = ProgramConfig::runs;
		vector<Partition> partitions(runs);
		vector<int_t> edge_cuts(runs);

#pragma omp parallel
#pragma omp single
		for (int_t i = 0; i < runs; ++i) {
#pragma omp task default(none) shared(graph, partitions, edge_cuts) firstprivate(i, k, M, runs)
			{
				partitions[i] = RecursivePartition(graph, k, M, 0);
				if (runs > 1) {
					edge_cuts[i] = PartitionMetrics::GetEdgeCut(graph, partitions[i]);
				}
			}
		}

		const auto best = std::min_element(edge_cuts.cbegin(), edge_cuts.cend());
		if (best == edge_cuts.cend()) {
			return {};
		}
		return std::move(partitions[best - edge_cuts.cbegin()]);
	}
} // namespace yagkp::Partitioner
