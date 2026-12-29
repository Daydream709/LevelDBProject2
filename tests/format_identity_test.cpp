#include "tsdb/db.hpp"
#include "../src/encoding.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <unistd.h>
#include <vector>

namespace fs=std::filesystem;
using namespace tsdb;
static std::vector<uint8_t> read(const fs::path& path){std::ifstream f(path,std::ios::binary);assert(f);return {std::istreambuf_iterator<char>(f),{}};}
static void write(const fs::path& path,const std::vector<uint8_t>& bytes){std::ofstream f(path,std::ios::binary|std::ios::trunc);f.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());assert(f);}
static bool rejected(const fs::path& path){try{auto db=DB::open(path.string());return false;}catch(const std::exception&){return true;}}
int main(){
 auto root=fs::temp_directory_path()/("tsdb-format-identity-"+std::to_string(getpid()));fs::remove_all(root);
 Options fixed;fixed.time_window_ticks=1000000;
 auto old=root/"old";{auto db=DB::open(old.string(),fixed);db->put({1,1,1},WriteOptions{true});db->checkpoint();}
 auto identity=read(old/"IDENTITY");
 assert(identity.size()==21&&std::string(identity.begin(),identity.begin()+9)=="TSDBROOT4");
 auto wal=read(old/"WAL"), manifest=read(old/"MANIFEST"), segment=read(old/"SEG7-1"), watermark=read(old/"WATERMARK-1");
 assert(wal.size()==28&&internal::get32(wal.data())==0x33424454);
 assert(manifest.size()==120&&internal::get32(manifest.data())==0x35464e4d);
 assert(watermark.size()==40&&internal::get32(watermark.data())==0x324d5754);
 for(char version : {'1','2','3'}){
  identity[8]=version;
  identity.resize(25);
  write(old/"IDENTITY",identity);
  assert(rejected(old));
  assert(read(old/"IDENTITY")==identity&&read(old/"WATERMARK-1")==watermark);
  assert(read(old/"WAL")==wal&&read(old/"MANIFEST")==manifest&&read(old/"SEG7-1")==segment);
 }
 auto legacy_manifest=root/"legacy-manifest";{auto db=DB::open(legacy_manifest.string(),fixed);db->put({1,1,1},WriteOptions{true});db->checkpoint();}
 auto old_manifest=read(legacy_manifest/"MANIFEST");
 internal::put32(old_manifest.data(),0x34464e4d);
 internal::put32(old_manifest.data()+4,2);
 write(legacy_manifest/"MANIFEST",old_manifest);
 auto old_log=read(legacy_manifest/"WAL"),old_index=read(legacy_manifest/"WATERMARK-1");bool export_message=false;
 try{auto db=DB::open(legacy_manifest.string());}catch(const std::exception& e){export_message=std::string(e.what()).find("export")!=std::string::npos;}
 assert(export_message&&read(legacy_manifest/"MANIFEST")==old_manifest&&read(legacy_manifest/"WAL")==old_log&&read(legacy_manifest/"WATERMARK-1")==old_index);
 auto wal_only=root/"wal-only";fs::create_directories(wal_only);std::vector<uint8_t> old_wal={1,2,3,4};write(wal_only/"WAL",old_wal);assert(rejected(wal_only));assert(read(wal_only/"WAL")==old_wal);assert(!fs::exists(wal_only/"IDENTITY"));
 for(auto name : {"SEG4-1","SEG6-1"}){
  auto orphan=root/name;fs::create_directories(orphan);
  std::vector<uint8_t> old_segment={1,2,3};write(orphan/name,old_segment);
  assert(rejected(orphan));assert(read(orphan/name)==old_segment);
  assert(!fs::exists(orphan/"IDENTITY")&&!fs::exists(orphan/"WAL"));
 }
 fs::remove_all(root);
}
