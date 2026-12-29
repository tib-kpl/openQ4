/*
===========================================================================

openQ4 cost-balanced batching of small ordered work items for frame jobs

Copyright (C) 2026 openQ4 contributors

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version.

===========================================================================
*/

#ifndef __PARALLEL_BATCH_PLAN_H__
#define __PARALLEL_BATCH_PLAN_H__

/*
===============================================================================

	RunFrameParallelFor wakes a worker for every chunk past the first and hands
	out equal item counts. Items that differ in cost by orders of magnitude (a
	three-particle spark beside a smoke column, a view test beside a light's
	whole set of shadow volumes) then either wake a worker for less work than
	the wake costs, or leave one worker with most of the wave.

	A plan cuts the ordered items into consecutive batches of similar estimated
	cost, none smaller than what is worth a wake. The caller runs the batches
	with a grain of one. The cut depends only on the costs and the two limits.

===============================================================================
*/

namespace openq4 {

struct parallelBatch_t {
	int		first;
	int		count;
};

// Cuts items 0 .. numItems-1 into at most maxBatches consecutive batches and
// returns how many were written. Every batch except the last costs at least
// minBatchCost, unless there is only one. costOf( i ) is in the caller's unit;
// anything below one counts as one.
template< class cost_t >
inline int ParallelBatch_Plan( const int numItems, const cost_t &costOf, const long long minBatchCost,
		const int maxBatches, parallelBatch_t *batches ) {
	if ( numItems <= 0 || maxBatches <= 0 || batches == nullptr ) {
		return 0;
	}

	long long total = 0;
	for ( int i = 0; i < numItems; ++i ) {
		const long long cost = costOf( i );
		total += cost > 0 ? cost : 1;
	}

	// A closed batch reaches the target, so no more than maxBatches can close.
	long long target = ( total + maxBatches - 1 ) / maxBatches;
	if ( target < minBatchCost ) {
		target = minBatchCost;
	}

	int numBatches = 0;
	int first = 0;
	long long running = 0;
	for ( int i = 0; i < numItems; ++i ) {
		const long long cost = costOf( i );
		running += cost > 0 ? cost : 1;
		if ( running >= target ) {
			batches[numBatches].first = first;
			batches[numBatches].count = i + 1 - first;
			++numBatches;
			first = i + 1;
			running = 0;
		}
	}
	if ( first < numItems ) {
		// A tail that is not worth a wake of its own joins the batch before it.
		if ( numBatches > 0 && ( running < minBatchCost || numBatches == maxBatches ) ) {
			batches[numBatches - 1].count = numItems - batches[numBatches - 1].first;
		} else {
			batches[numBatches].first = first;
			batches[numBatches].count = numItems - first;
			++numBatches;
		}
	}
	return numBatches;
}

// More batches than threads let a thread that drew cheap ones take another;
// past a few each they only add claims.
inline int ParallelBatch_MaxForWorkers( const int numWorkers, const int maxBatches ) {
	const int wanted = ( numWorkers + 1 ) * 3;
	return wanted < maxBatches ? wanted : maxBatches;
}

} // namespace openq4

#endif /* !__PARALLEL_BATCH_PLAN_H__ */
