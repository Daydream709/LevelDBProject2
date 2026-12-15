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
 auto old=root/"old";{auto db=DB::open(old.string());db->put({1,1,1},WriteOptions{true});db->checkpoint();}
 auto identity=read(old/"IDENTITY");assert(identity.size()==25);identity[8]='2';internal::put32(identity.data()+21,internal::crc(identity.data(),21));write(old/"IDENTITY",identity);
 auto wal=read(old/"WAL"), manifest=read(old/"MANIFEST"), segment=read(old/"SEG6-1");assert(rejected(old));assert(read(old/"IDENTITY")==identity);assert(read(old/"WAL")==wal&&read(old/"MANIFEST")==manifest&&read(old/"SEG6-1")==segment);
 auto legacy_manifest=root/"legacy-manifest";{auto db=DB::open(legacy_manifest.string());db->put({1,1,1},WriteOptions{true});db->checkpoint();}
 auto old_manifest=read(legacy_manifest/"MANIFEST");internal::put32(old_manifest.data()+4,1);internal::put32(old_manifest.data()+old_manifest.size()-4,internal::crc(old_manifest.data(),old_manifest.size()-4));write(legacy_manifest/"MANIFEST",old_manifest);
 auto old_log=read(legacy_manifest/"WAL"),old_index=read(legacy_manifest/"WATERMARK-1");bool export_message=false;
 try{auto db=DB::open(legacy_manifest.string());}catch(const std::exception& e){export_message=std::string(e.what()).find("export")!=std::string::npos;}
 assert(export_message&&read(legacy_manifest/"MANIFEST")==old_manifest&&read(legacy_manifest/"WAL")==old_log&&read(legacy_manifest/"WATERMARK-1")==old_index);
 auto wal_only=root/"wal-only";fs::create_directories(wal_only);std::vector<uint8_t> old_wal={1,2,3,4};write(wal_only/"WAL",old_wal);assert(rejected(wal_only));assert(read(wal_only/"WAL")==old_wal);assert(!fs::exists(wal_only/"IDENTITY"));
 auto orphan=root/"orphan";fs::create_directories(orphan);std::vector<uint8_t> old_segment={1,2,3};write(orphan/"SEG4-1",old_segment);assert(rejected(orphan));assert(read(orphan/"SEG4-1")==old_segment);
 fs::remove_all(root);
}
