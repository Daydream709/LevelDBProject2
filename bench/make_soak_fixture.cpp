#include "tsdb/db.hpp"
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <vector>
using namespace tsdb;
int main(int argc,char** argv){if(argc!=3||std::filesystem::exists(argv[1]))return 2;int times=std::stoi(argv[2]);auto db=DB::open(argv[1]);for(int t=0;t<times;++t)for(int b=0;b<10;++b){std::vector<Point> p;for(int id=b*1000;id<(b+1)*1000;++id)p.push_back({uint64_t(id),t,double(t*10000+id)});db->write_batch(p);}db->checkpoint();}
