#include "yagkp/uncoarsening.hpp"

#include <array>
#include <stdexcept>

#include "yagkp/buckets.hpp"
#include "yagkp/config.hpp"
#include "yagkp/parallel.hpp"

namespace yagkp::Uncoarser {

	namespace {
		// Each finer vertex inherits the side of its coarse vertex.
		Bisection DirectMapping(
		    const CoarseLevel& coarse_level,
		    const Bisection& coarse_partition
		) {
			const int_t n = coarse_level.uncoarse_to_coarse.size();
			Bisection prev_partition(n);

#pragma omp taskloop default(shared)                                                               \
    grainsize(ProgramConfig::parallel_loop_grain_size) if (parallel::UseLoopTasks(n))
			for (int_t i = 0; i < n; ++i) {
				prev_partition[i] = coarse_partition[coarse_level.uncoarse_to_coarse[i]];
			}

			return prev_partition;
		}

		inline int_t GetGain(int_t V, const UndirectedGraph& graph, const Bisection& partition) {
			int_t gain = 0;
			for (auto [next_V, w]: graph[V]) {
				if (partition[V] != partition[next_V]) {
					gain += w;
				}
				else {
					gain -= w;
				}
			}
			return gain;
		}

		inline int_t Side(Part part) {
			return part == Part::First ? 0 : 1;
		}

		using GainQueues = array<BucketPriorityQueue, 2>;

		GainQueues GetGainQueues(
		    const UndirectedGraph& graph,
		    const Bisection& partition,
		    const int_t max_possible_gain,
		    vector<int_t>& initial_gains
		) {
			GainQueues heaps{
			    BucketPriorityQueue(graph.n, -max_possible_gain, max_possible_gain),
			    BucketPriorityQueue(graph.n, -max_possible_gain, max_possible_gain)
			};
			if (initial_gains.empty()) {
				for (int_t v = 0; v < graph.n; ++v) {
					heaps[Side(partition[v])].insert(GetGain(v, graph, partition), v);
				}
				return heaps;
			}

#pragma omp taskloop default(shared) grainsize(ProgramConfig::parallel_loop_grain_size)
			for (int_t v = 0; v < graph.n; ++v) {
				initial_gains[v] = GetGain(v, graph, partition);
			}

			// Insertion order determines which vertex is picked first within a bucket.
			for (int_t v = 0; v < graph.n; ++v) {
				heaps[Side(partition[v])].insert(initial_gains[v], v);
			}
			return heaps;
		}

		array<int_t, 2> GetPartWeights(const UndirectedGraph& graph, const Bisection& partition) {
			array<int_t, 2> weights = {0, 0};
			for (int_t curr_V = 0; curr_V < graph.n; curr_V++) {
				weights[Side(partition[curr_V])] += graph.vertex_weights[curr_V];
			}
			return weights;
		}

		void MoveVertex(
		    const int_t v,
		    const int_t weight,
		    Bisection& partition,
		    array<int_t, 2>& weights
		) {
			const int_t from = Side(partition[v]);
			weights[from] -= weight;
			weights[1 - from] += weight;
			partition[v] = GetOtherPart(partition[v]);
		}

		inline void UpdateNearGains(
		    int_t V,
		    const UndirectedGraph& graph,
		    const Bisection& partition,
		    GainQueues& heaps
		) {
			// add() skips vertices that have already been extracted.
			for (auto [near_V, w]: graph[V]) {
				const int_t delta = partition[near_V] == partition[V] ? -2 * w : 2 * w;
				heaps[Side(partition[near_V])].add(delta, near_V);
			}
		}

		/**
		 * @brief Improves the partition of the graph with Kernighan-Lin and fixes its balance.
		 *
		 * @param graph graph to refine
		 * @param current_partition partition of this graph
		 * @param C1 restriction on the 1st part
		 * @param C2 restriction on the 2nd part
		 */
		void KernighanLinBlocking(
		    const UndirectedGraph& graph,
		    Bisection& current_partition,
		    const int_t C1,
		    const int_t C2
		) {
			const int_t n           = graph.n;
			const array<int_t, 2> C = {C1, C2};

			int_t max_possible_gain = 0;
#pragma omp taskloop default(shared) reduction(max : max_possible_gain)                            \
    grainsize(ProgramConfig::parallel_loop_grain_size) if (parallel::UseLoopTasks(n))
			for (int_t curr_V = 0; curr_V < n; ++curr_V) {
				int_t current_possible_gain = 0;
				for (auto [next_V, w]: graph[curr_V]) {
					current_possible_gain += w;
				}
				setmax(max_possible_gain, current_possible_gain);
			}

			vector<int_t> initial_gains(parallel::UseLoopTasks(n) ? n : 0);
			array<int_t, 2> weights = GetPartWeights(graph, current_partition);
			if (weights[0] > C[0] || weights[1] > C[1]) {
				GainQueues heaps =
				    GetGainQueues(graph, current_partition, max_possible_gain, initial_gains);

				for (int_t from = 0; from < 2; from++) {
					const int_t to = 1 - from;
					while (weights[from] > C[from] && !heaps[from].empty()) {
						const int_t curr_V = heaps[from].extract().second;

						const int_t weight = graph.vertex_weights[curr_V];
						if (weights[to] + weight <= C[to]) {
							MoveVertex(curr_V, weight, current_partition, weights);
							UpdateNearGains(curr_V, graph, current_partition, heaps);
						}
					}
				}
			}

			vector<int_t> moves_since_best;
			for (int_t run_number = 0; run_number < ProgramConfig::uncoarsening_KernighanLin_runs;
			     run_number++) {
				GainQueues heaps =
				    GetGainQueues(graph, current_partition, max_possible_gain, initial_gains);
				int_t loss      = 0; // Current cut minus the best cut in this pass.
				int_t waste_cnt = 0;

				while (waste_cnt < ProgramConfig::uncoarsening_KernighanLin_waste_limit) {

					int_t from;
					if (weights[0] > C[0]) {
						from = 0;
					}
					else if (weights[1] > C[1]) {
						from = 1;
					}
					else if (heaps[0].empty() && heaps[1].empty()) {
						break;
					}
					else if (heaps[0].empty()) {
						from = 1;
					}
					else if (heaps[1].empty()) {
						from = 0;
					}
					else {
						const auto [gain0, V0] = heaps[0].top();
						const auto [gain1, V1] = heaps[1].top();

						const bool fits0 = weights[1] + graph.vertex_weights[V0] <= C[1];
						const bool fits1 = weights[0] + graph.vertex_weights[V1] <= C[0];

						if (!fits0 && !fits1) {
							heaps[0].extract();
							heaps[1].extract();
							continue;
						}
						else if (!fits0) {
							from = 1;
						}
						else if (!fits1) {
							from = 0;
						}
						else if (gain0 != gain1) {
							from = gain0 > gain1 ? 0 : 1;
						}
						else {
							from = C[0] - weights[0] <= C[1] - weights[1] ? 0 : 1;
						}
					}

					if (heaps[from].empty()) {
						break;
					}

					const int_t to      = 1 - from;
					auto [gain, curr_V] = heaps[from].extract();

					const int_t weight = graph.vertex_weights[curr_V];
					if (weights[to] + weight > C[to]) {
						continue;
					}

					MoveVertex(curr_V, weight, current_partition, weights);
					UpdateNearGains(curr_V, graph, current_partition, heaps);

					loss -= gain;
					if (loss < 0) {
						waste_cnt = 0;
					}
					else {
						++waste_cnt;
					}

					// Keep the latest partition when the cut ties the best.
					if (loss <= 0) {
						loss = 0;
						moves_since_best.clear();
					}
					else {
						moves_since_best.push_back(curr_V);
					}
				}

				while (!moves_since_best.empty()) {
					const int_t v = moves_since_best.back();
					MoveVertex(v, graph.vertex_weights[v], current_partition, weights);
					moves_since_best.pop_back();
				}
			}
		}
	} // namespace

	Bisection RestorePartition(
	    const UndirectedGraph& graph,
	    const vector<CoarseLevel>& levels,
	    Bisection partition,
	    const int_t C1,
	    const int_t C2
	) {
		using Method        = ProgramConfig::UncoarseningMethod;
		const Method method = ProgramConfig::uncoarsening_method;
		const bool refine   = method == Method::KernighanLin;
		if (!refine && method != Method::DirectMapping) {
			throw std::logic_error("Unknown uncoarsening method");
		}

		const int_t level_count = levels.size();
		for (int_t i = level_count - 1; i >= 0; --i) {
			partition = DirectMapping(levels[i], partition);
			if (refine && i > 0) {
				KernighanLinBlocking(levels[i - 1].coarsened_graph, partition, C1, C2);
			}
		}

		if (refine) {
			KernighanLinBlocking(graph, partition, C1, C2);
		}
		return partition;
	}
} // namespace yagkp::Uncoarser
