#pragma once

#ifdef _OPENMP
#include <omp.h>
#endif

#include "yagkp/config.hpp"
#include "yagkp/types.hpp"

namespace yagkp::parallel {
#ifdef _OPENMP
	inline constexpr bool enabled = true;
#else
	inline constexpr bool enabled = false;
#endif

	inline int_t MaxThreads() {
#ifdef _OPENMP
		return omp_get_max_threads();
#else
		return 1;
#endif
	}

	inline int_t ThreadId() {
#ifdef _OPENMP
		return omp_get_thread_num();
#else
		return 0;
#endif
	}

	// Use the current team only for loops large enough to split.
	inline bool UseLoopTasks([[maybe_unused]] int_t n) {
#ifdef _OPENMP
		return n >= ProgramConfig::parallel_loop_min_vertices && omp_in_parallel();
#else
		return false;
#endif
	}
} // namespace yagkp::parallel
