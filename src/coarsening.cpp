#include "yagkp/coarsening.hpp"

#include <algorithm>
#include <atomic>
#include <stdexcept>
#include <utility>
#include <vector>

#include "yagkp/config.hpp"
#include "yagkp/crs.hpp"
#include "yagkp/random.hpp"
#include "yagkp/types.hpp"

namespace yagkp::Coarser {

	namespace {

		vector<int_t>& ThreadMarker(const int_t size) {
			thread_local vector<int_t> marker;
			if (static_cast<int_t>(marker.size()) < size) {
				marker.resize(size, -1);
			}
			return marker;
		}

		// graph: the graph to contract; included_ew: edge weight inside each of its vertices
		CoarseLevel ContractMatching(
		    const UndirectedGraph& graph,
		    const vector<int_t>& included_ew,
		    Matching matching
		) {
			const int_t n = graph.n;

			const int_t grain_size = ProgramConfig::parallel_loop_grain_size;
			const bool is_parallel = (n >= ProgramConfig::parallel_loop_min_vertices);

			// 1. Build the mappings between fine and coarse vertices.

			CRS<int_t> coarse_to_uncoarse(std::move(matching));
			const int_t coarse_n = coarse_to_uncoarse.row_count();
			vector<int_t> uncoarse_to_coarse(n);

#pragma omp taskloop default(shared) grainsize(grain_size) if (is_parallel)
			for (int_t group = 0; group < coarse_n; ++group) {
				for (int_t vertex: coarse_to_uncoarse[group]) {
					uncoarse_to_coarse[vertex] = group;
				}
			}

			// 2. Compute vertex weights and an upper bound on each coarse degree.

			UndirectedGraph coarsened_graph;
			coarsened_graph.n                   = coarse_n;
			coarsened_graph.total_vertex_weight = graph.total_vertex_weight;
			coarsened_graph.vertex_weights.resize(coarse_n, 0);

			vector<int_t> degree(coarse_n, 0);

#pragma omp taskloop default(shared) grainsize(grain_size) if (is_parallel)
			for (int_t c_curr_V = 0; c_curr_V < coarse_n; ++c_curr_V) {
				for (int_t u_curr_V: coarse_to_uncoarse[c_curr_V]) {
					coarsened_graph.vertex_weights[c_curr_V] += graph.vertex_weights[u_curr_V];
					degree[c_curr_V] += graph.neighbours[u_curr_V].size();
				}
			}

			// 3. Merge edges to the same coarse neighbour within each row.
			struct Edge {
				int_t neighbour;
				int_t weight;
			};
			auto edges = CRS<Edge>::from_row_sizes(degree);
			vector<int_t> internal_edge_weight(coarse_n, 0);

#pragma omp taskloop default(shared) grainsize(grain_size) if (is_parallel)
			for (int_t c_curr_V = 0; c_curr_V < coarse_n; ++c_curr_V) {
				vector<int_t>& marker = ThreadMarker(coarse_n);

				auto row   = edges[c_curr_V];
				int_t used = 0;

				for (int_t u_curr_V: coarse_to_uncoarse[c_curr_V]) {
					for (auto [u_next_V, w]: graph[u_curr_V]) {
						int_t c_next_V = uncoarse_to_coarse[u_next_V];
						if (c_next_V == c_curr_V) {
							internal_edge_weight[c_curr_V] += w;
							continue;
						}
						int_t& slot = marker[c_next_V];
						if (slot == -1) {
							slot      = used++;
							row[slot] = {c_next_V, w};
						}
						else {
							row[slot].weight += w;
						}
					}
				}

				for (const Edge& edge: row.first(used)) {
					marker[edge.neighbour] = -1;
				}
				degree[c_curr_V] = used;
			}

			coarsened_graph.neighbours = CRS<int_t>::from_row_sizes(degree);
			const int_t entries        = coarsened_graph.neighbours.value_count();
			coarsened_graph.m          = entries / 2;
			coarsened_graph.edge_weights.resize(entries);

			// 4. included_ew_in_vertex

			vector<int_t> included_ew_in_vertex(coarse_n, 0);

#pragma omp taskloop default(shared) grainsize(grain_size) if (is_parallel)
			for (int_t c_curr_V = 0; c_curr_V < coarse_n; ++c_curr_V) {
				auto neighbours    = coarsened_graph.neighbours[c_curr_V];
				const int_t offset = coarsened_graph.neighbours.row_offsets()[c_curr_V];
				auto row           = edges[c_curr_V];
				for (int_t i = 0; i < degree[c_curr_V]; ++i) {
					neighbours[i]                            = row[i].neighbour;
					coarsened_graph.edge_weights[offset + i] = row[i].weight;
				}

				for (int_t u_curr_V: coarse_to_uncoarse[c_curr_V]) {
					included_ew_in_vertex[c_curr_V] += included_ew[u_curr_V];
				}
				included_ew_in_vertex[c_curr_V] += internal_edge_weight[c_curr_V] / 2;
			}

			return CoarseLevel{
			    std::move(uncoarse_to_coarse),
			    std::move(coarse_to_uncoarse),
			    std::move(coarsened_graph),
			    std::move(included_ew_in_vertex)
			};
		}

		template <typename EdgeRating>
		Matching GetGreedyMatching(
		    const UndirectedGraph& graph,
		    const int_t k,
		    const EdgeRating& edge_rating
		) {
			const int_t n = graph.n;

			vector<int_t> permutation = GetRandomPermutation(n);

			// Concurrent proposals may overwrite each other. Only reciprocal choices
			// survive the taskgroup below. A slot publishes no data besides its ID.
			using Partner = std::atomic_ref<int_t>;
			static_assert(Partner::is_always_lock_free);
			static_assert(alignof(int_t) >= Partner::required_alignment);
			vector<int_t> matching(n, -1);

			int_t max_allowed_size = graph.total_vertex_weight;
			if (ProgramConfig::coarsening_clusterization_prohibition) {
				max_allowed_size = (int_t)(((fp_t)(max_allowed_size) / (fp_t)(k)) *
				                           ProgramConfig::coarsening_clusterization_size_factor);
			}

			const int_t grain_size = ProgramConfig::parallel_loop_grain_size;
			const bool is_parallel = (n >= ProgramConfig::parallel_loop_min_vertices);

#pragma omp taskloop default(none) shared(graph, edge_rating, permutation, matching)               \
    firstprivate(n, max_allowed_size) grainsize(grain_size) if (is_parallel)
			for (int_t i = 0; i < n; ++i) {
				const int_t curr_V = permutation[i];
				if (Partner(matching[curr_V]).load(std::memory_order_relaxed) != -1) {
					continue;
				}
				int_t best_V;
				fp_t best_rating;
				bool found = false;

				for (auto [next_V, w]: graph[curr_V]) {
					if (next_V == curr_V) {
						continue;
					}
					if (graph.vertex_weights[curr_V] + graph.vertex_weights[next_V] >
					    max_allowed_size) {
						continue;
					}
					if (Partner(matching[next_V]).load(std::memory_order_relaxed) != -1) {
						continue;
					}

					fp_t rating = edge_rating(curr_V, next_V, w);
					if (!found || rating > best_rating) {
						best_V      = next_V;
						best_rating = rating;
						found       = true;
					}
				}

				if (found) {
					Partner(matching[best_V]).store(curr_V, std::memory_order_relaxed);
					Partner(matching[curr_V]).store(best_V, std::memory_order_relaxed);
				}
			}

			// No atomic_ref outlives the taskloop. Reuse the permutation buffer.
			Matching result{std::move(permutation)};
			int_t unmatched_begin = n;
			for (int_t vertex = 0; vertex < n; ++vertex) {
				const int_t partner = matching[vertex];
				if (partner == -1 || matching[partner] != vertex) {
					result.vertices[--unmatched_begin] = vertex;
				}
				else if (vertex < partner) {
					const int_t begin          = 2 * result.pair_count;
					result.vertices[begin]     = vertex;
					result.vertices[begin + 1] = partner;
					++result.pair_count;
				}
			}
			return result;
		}

		Matching RandomMatching(const UndirectedGraph& graph, const int_t k) {
			return GetGreedyMatching(graph, k, [](int_t, int_t, int_t) { return 0; });
		}

		Matching LightEdgeMatching(const UndirectedGraph& graph, const int_t k) {
			return GetGreedyMatching(graph, k, [](int_t, int_t, int_t w) { return -w; });
		}

		Matching HeavyEdgeMatching(const UndirectedGraph& graph, const int_t k) {
			return GetGreedyMatching(graph, k, [](int_t, int_t, int_t w) { return w; });
		}

		Matching HeavyCliqueMatching(
		    const UndirectedGraph& graph,
		    const vector<int_t>& included_ew,
		    const int_t k
		) {
			auto clique_density = [&graph,
			                       &included_ew](int_t curr_V, int_t next_V, int_t w) -> fp_t {
				int_t total_W = graph.vertex_weights[curr_V] + graph.vertex_weights[next_V];
				return 2.0 * fp_t(w + included_ew[curr_V] + included_ew[next_V]) /
				       fp_t(
				           std::max(
				               1ll,
				               static_cast<long long>(total_W) * static_cast<long long>(total_W - 1)
				           )
				       );
			};
			return GetGreedyMatching(graph, k, clique_density);
		}

		Matching GetMatching(
		    const UndirectedGraph& graph,
		    const vector<int_t>& included_ew,
		    const int_t k
		) {
			using Method = ProgramConfig::CoarseningMethod;

			switch (ProgramConfig::coarsening_method) {
			case Method::RandomMatching:
				return RandomMatching(graph, k);

			case Method::LightEdgeMatching:
				return LightEdgeMatching(graph, k);

			case Method::HeavyEdgeMatching:
				return HeavyEdgeMatching(graph, k);

			case Method::HeavyCliqueMatching:
				return HeavyCliqueMatching(graph, included_ew, k);
			}

			throw std::logic_error("Unknown coarsening method");
		}
	} // namespace

	vector<CoarseLevel> GetCoarseLevels(const UndirectedGraph& graph, const int_t k) {
		vector<CoarseLevel> levels;
		levels.reserve(ProgramConfig::coarsening_iterations_limit);

		const int_t target_vertex_count = std::max<int_t>(
		    2,
		    std::min(ProgramConfig::coarsening_vertex_count_limit, graph.n / k / 2)
		);

		// The vertices of the original graph contain no edges
		const vector<int_t> no_included_ew(graph.n, 0);

		for (int_t i = 0; i < ProgramConfig::coarsening_iterations_limit; ++i) {
			// The graph to contract now: the original one or the coarsest so far
			const UndirectedGraph& current = levels.empty() ? graph : levels.back().coarsened_graph;
			const vector<int_t>& included_ew =
			    levels.empty() ? no_included_ew : levels.back().included_ew_in_vertex;

			if (current.n <= target_vertex_count) {
				break;
			}

			CoarseLevel level =
			    ContractMatching(current, included_ew, GetMatching(current, included_ew, k));

			if (level.coarsened_graph.n >
			    ProgramConfig::coarsening_min_reduction_fraction * current.n) {
				break;
			}

			levels.push_back(std::move(level));
		}
		return levels;
	}
} // namespace yagkp::Coarser