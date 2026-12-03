#define TSDB_QUERY_RUNS
#include "query_impl.hpp"
namespace tsdb {
// Creation-time policy: separate compilation keeps scalar cursor implementations
// intact, including their fallback. No feature branch is added to next().
bool query_runs_eligible(int64_t window){return window>0;}
std::unique_ptr<AggregateCursor> query_aggregate_isolated(const std::shared_ptr<DB::State>& state,const std::vector<uint64_t>& ids,int64_t start,int64_t end,int64_t window,Operation op){
 auto ticket=std::make_shared<QueryLease>(state,ids.size());
 auto cursor=std::make_unique<ScanImpl<true>>(state,ticket,ids,start,end,window);
 return std::make_unique<AggregateImpl>(std::move(cursor),std::move(ticket),start,end,window,op);
}
}
