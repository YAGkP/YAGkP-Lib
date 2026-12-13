#include "yagkp/graph.hpp"

#include "mmio/matrix.hpp"

namespace yagkp {

	UndirectedGraph::UndirectedGraph() {
	}

	UndirectedGraph::UndirectedGraph(
	    const string& file_name,
	    const string& format,
	    bool ignore_eweights
	) {
		const spMtx<double> matrix(file_name.c_str(), format);

		n = static_cast<int_t>(matrix.m);
		// Every edge is read in both directions, so there are 2m entries
		const int_t entries = static_cast<int_t>(matrix.nz);
		m                   = entries / 2;

		neighbours.reserve(n, entries);
		for (int_t vertex = 0; vertex < n; ++vertex) {
			neighbours.append_row();
			for (int_t pos = matrix.Rst[vertex]; pos < matrix.Rst[vertex + 1]; ++pos) {
				neighbours.push_back(matrix.Col[pos]);
			}
		}

		vertex_weights.assign(n, 1);
		total_vertex_weight = n;
		if (matrix.Val != nullptr && !ignore_eweights) {
			edge_weights.assign(matrix.Val, matrix.Val + entries);
		}
		else {
			edge_weights.assign(entries, 1);
		}
	}

	UndirectedGraph UndirectedGraph::selectSubgraph(const vector<int_t>& sub_vertices) const {
		UndirectedGraph subgraph;

		subgraph.n = sub_vertices.size();
		subgraph.vertex_weights.reserve(subgraph.n);
		vector<int_t> original_to_sub(n, -1);
		for (int_t i = 0; i < subgraph.n; ++i) {
			const int_t v      = sub_vertices[i];
			original_to_sub[v] = i;
			subgraph.vertex_weights.push_back(vertex_weights[v]);
			subgraph.total_vertex_weight += vertex_weights[v];
		}

		for (int_t vertex: sub_vertices) {
			subgraph.neighbours.append_row();
			for (auto [neighbour, weight]: (*this)[vertex]) {
				const int_t sub_vertex = original_to_sub[neighbour];
				if (sub_vertex != -1) {
					subgraph.neighbours.push_back(sub_vertex);
					subgraph.edge_weights.push_back(weight);
				}
			}
		}
		subgraph.m = subgraph.neighbours.value_count() / 2;

		return subgraph;
	}

} // namespace yagkp