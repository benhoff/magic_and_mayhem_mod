#include "../runtime/scene/world_generic_state.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <stdexcept>
#include <vector>

namespace {
void require(bool yes, const char* problem) {
    if (!yes) throw std::runtime_error(problem);
}

void word(std::vector<uint8_t>& frame, unsigned at, uint32_t value) {
    for (unsigned i = 0; i != 4; ++i)
        frame.at(at+i) = static_cast<uint8_t>(value >> (8*i));
}

std::vector<uint8_t> make_frame(const std::vector<std::vector<uint8_t>>& rows, unsigned width) {
    const unsigned table = 40 + rows.size()*8;
    unsigned colour_start = table;
    for (const auto& row : rows) colour_start += row.size();
    std::vector<uint8_t> frame(colour_start);
    word(frame,4,width);
    word(frame,8,rows.size());
    unsigned control = table, pixel = colour_start;
    for (unsigned i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        word(frame,40+8*i,control);
        word(frame,44+8*i,pixel);
        for (unsigned j=0; j<row.size(); ++j) {
            frame[control++] = row[j];
            if (j&1) {
                pixel += row[j];
                frame.resize(pixel,0x8e);
            }
        }
    }
    word(frame,0,frame.size());
    return frame;
}

bool equal(const MnmWorldGenericState& a,const MnmWorldGenericState& b) {
    return std::memcmp(a.words,b.words,sizeof(a.words))==0 && a.eax==b.eax &&
           a.flags==b.flags && a.clear_c1==b.clear_c1 && a.x==b.x && a.y==b.y;
}

MnmWorldTerrainValidation terrain_validation{};
unsigned copied_prefixes=0;
const MnmWorldTerrainReuse reuse={
    &terrain_validation,
    [](const uint8_t* a,const uint8_t* b,uint32_t n)->int{return std::memcmp(a,b,n)==0;},
    [](void* dst,const void* src,uint32_t n){++copied_prefixes;std::memcpy(dst,src,n);},
};

bool compare(const std::vector<uint8_t>& frame,int x,int y,int left,int top,unsigned right,
             unsigned bottom,unsigned random_state,bool valid_fx=true,
             MnmWorldTerrainValidation* entry=&terrain_validation) {
    uint32_t scratch[16], saved[13];
    for (unsigned i=0; i<16; ++i) scratch[i]=random_state+i*309713u;
    for (unsigned i=0; i<13; ++i) saved[i]=random_state-i*310103u;
    uint8_t fx[512]={}, current_fx[512];
    fx[0]=valid_fx?0x3f:0x3e;
    fx[1]=3;fx[3]=uint8_t((random_state&7)*8+2);
    MnmWorldGenericInput in={frame.data(),static_cast<uint32_t>(frame.size()),0x100000,
        0x200000u+(random_state&2),right,bottom,right+8,3,1,left,top,x,y};
    MnmWorldGenericState previous={},fused={},cached={},prepared={};
    previous.eax=fused.eax=cached.eax=prepared.eax=0xa98b7821u;
    const bool refusal=mnm_world_generic_prepare(&in,scratch,fx,&previous)!=0;
    require(refusal==(mnm_world_generic_prepare_mode(&in,scratch,fx,&fused,1,nullptr)!=0),"terrain admission");
    require(equal(previous,fused),"terrain caller state");
    MnmWorldTerrainReuse current_reuse=reuse;
    current_reuse.entry=entry;
    require(refusal==(mnm_world_generic_prepare_cached(&in,scratch,fx,&cached,1,nullptr,&current_reuse)!=0),
            "cached terrain admission");
    require(equal(previous,cached),"cached terrain caller state");
    const auto width=mnm_world_run_word(frame.data()+4), rows=mnm_world_run_word(frame.data()+8);
    std::vector<uint8_t> wire;
    if (width && width<=2048 && rows && rows<=MNM_TS_MAX_ROWS) {
        std::vector<MnmWorldTerrainRun> summary(rows);
        if (mnm_world_generic_frame(frame.data(),in.bytes,width,rows,3,1,nullptr,summary.data())) {
            wire.resize(rows*MNM_TS_RUN_BYTES);
            for (unsigned row=0; row<rows; ++row) {
                word(wire,row*MNM_TS_RUN_BYTES,summary[row].row);
                word(wire,row*MNM_TS_RUN_BYTES+4,summary[row].start | uint32_t(summary[row].end)<<16);
            }
        }
    }
    require(refusal==(mnm_world_generic_prepare_with_runs(&in,scratch,fx,&prepared,1,nullptr,nullptr,
            wire.empty()?nullptr:wire.data())!=0),"host-prepared terrain admission");
    require(equal(previous,prepared),"host-prepared terrain caller state");
    if (refusal) {
        require(fused.eax==0xa98b7821u,"refusal touched output");
        return false;
    }
    std::memcpy(current_fx,fx,sizeof(fx));
    uint32_t current_scratch[16], current_saved[13];
    std::memcpy(current_scratch,scratch,sizeof(scratch));
    std::memcpy(current_saved,saved,sizeof(saved));
    mnm_world_generic_commit(&previous,scratch,saved,fx);
    mnm_world_generic_commit(&prepared,current_scratch,current_saved,current_fx);
    require(std::memcmp(scratch,current_scratch,sizeof(scratch))==0 &&
            std::memcmp(saved,current_saved,sizeof(saved))==0 &&
            std::memcmp(fx,current_fx,sizeof(fx))==0,"terrain commit");
    return true;
}

void prefix_reuse() {
    auto frame=make_frame({{1,3,2},{6},{0,4,2},{6}},6);
    terrain_validation.prefix_size=0;
    const unsigned start=copied_prefixes;
    require(compare(frame,-1,1,0,0,10,9,23),"warm cache");
    require(copied_prefixes==start+1,"cold prefix retained");
    for (int y=-5; y<7; ++y)
        require(compare(frame,5,y,0,0,10,4,75),"reuse across vertical clips");
    frame.back()^=1;
    require(compare(frame,-1,1,0,0,10,9,99),"pixel change keeps validation");
    require(copied_prefixes==start+1,"pixel data is outside validation");
    const uint32_t run=mnm_raster_word(frame.data()+40);
    const uint8_t old=frame[run];
    frame[run]=100;
    require(!compare(frame,-1,1,0,0,10,9,37),"changed invalid run");
    require(terrain_validation.prefix_size==0,"refusal does not seed cache");
    frame[run]=old;
    require(compare(frame,-1,1,0,0,10,9,37),"rebuild exact prefix");
    require(copied_prefixes==start+2,"refusal invalidates partial summary");
    word(frame,44,frame.size()+1);
    require(!compare(frame,5,2,0,0,10,3,56),"out of range prefix");
}

unsigned synthetic() {
    std::mt19937 random(0x59603e);
    unsigned accepted=0,refused=0;
    for (unsigned sample=0; sample<4000; ++sample) {
        const unsigned width=1+random()%192,height=1+random()%12;
        std::vector<std::vector<uint8_t>> rows(height);
        for (auto& row : rows) {
            unsigned remaining=width;
            while (remaining) {
                unsigned count=random()%(remaining+1);
                row.push_back(static_cast<uint8_t>(count));
                remaining-=count;
                if (!remaining) break;
                count=1+random()%remaining;
                row.push_back(static_cast<uint8_t>(count));
                remaining-=count;
            }
        }
        auto frame=make_frame(rows,width);
        const auto assert_compare=[&](const auto& bytes,bool expect) {
            const bool result=compare(bytes,int(random()%320)-180,int(random()%64)-42,
                random()%12,random()%6,65+random()%112,11+random()%30,random());
            if (expect) require(result,"valid fixture refused");
            if (result) ++accepted;
            else ++refused;
        };
        assert_compare(frame,true);
        for (unsigned edit=0; edit<5; ++edit) {
            auto damaged=frame;
            damaged[random()%damaged.size()]^=uint8_t(1+random()%255);
            assert_compare(damaged,false);
        }
        require(!compare(frame,5,2,0,0,96,40,random(),false),"bad FPU accepted");
    }
    require(accepted>4000 && refused>400,"fixture coverage");
    return accepted+refused+4000;
}

void collision_reuse() {
    MnmWorldTerrainValidationSet set{};
    auto first=make_frame({{1,3,2},{6},{0,4,2},{6}},6);
    auto second=make_frame({{0,2,4},{6},{1,2,3},{6}},6);
    auto third=make_frame({{2,2,2},{6},{0,3,3},{6}},6);
    constexpr uint32_t first_address=0x100000,second_address=0x200000,third_address=0x300000;
    auto draw=[&](const std::vector<uint8_t>& frame,uint32_t address){
        auto* entry=mnm_world_terrain_validation_entry(&set,address);
        return compare(frame,-1,1,0,0,10,9,address,true,entry);
    };
    const unsigned before=copied_prefixes;
    require(draw(first,first_address)&&draw(second,second_address),"admit colliding frames");
    require(copied_prefixes==before+2,"seed both entries");
    require(draw(first,first_address)&&draw(second,second_address),"reuse both colliding frames");
    require(copied_prefixes==before+2,"warm collision revalidated");
    require(draw(third,third_address)&&draw(second,second_address),"keep the recently used entry");
    require(copied_prefixes==before+3,"wrong collision eviction");
    auto corrupted=second;
    corrupted[mnm_raster_word(corrupted.data()+40)]=100;
    require(!draw(corrupted,second_address),"matching address reused changed invalid prefix");
    require(draw(second,second_address),"restore changed prefix");
    require(copied_prefixes==before+4,"restore exactly one validated entry");
    require(draw(first,first_address),"revalidate the evicted frame");
    require(copied_prefixes==before+5,"evicted frame unexpectedly remained resident");
}

unsigned captured(const char* filename) {
    std::ifstream input(filename,std::ios::binary);
    require(input.good(),"capture open");
    const auto read=[&](auto* data,std::size_t count){
        require(bool(input.read(reinterpret_cast<char*>(data),count)),"capture extent");
    };
    std::array<uint8_t,8> magic{};
    read(magic.data(),magic.size());
    require(std::memcmp(magic.data(),"MNMTCS01",8)==0,"capture identity");
    unsigned checked=0;
    for (unsigned i=0;i<2258;++i) {
        std::array<uint8_t,28> record{};
        read(record.data(),record.size());
        const auto field=[&](unsigned k){return mnm_raster_word(record.data()+4*k);};
        require(field(0)>=40 && field(0)<=3540,"frame extent");
        std::vector<uint8_t> frame(field(0));
        read(frame.data(),frame.size());
        auto x=static_cast<int32_t>(field(1)),y=static_cast<int32_t>(field(2));
        require(compare(frame,x,y,field(3),field(4),field(5),field(6),i),"captured terrain refused");
        require(compare(frame,-15,y,field(3),field(4),field(5),field(6),i),"clipped terrain refused");
        checked+=2;
    }
    require(input.peek()==EOF,"capture trailing input");
    return checked;
}
}

int main(int argc,char** argv) {
    prefix_reuse();
    collision_reuse();
    std::puts("Terrain prefix reuse and refusal checks passed");
    const unsigned cases=synthetic();
    std::printf("%u synthetic terrain state cases\n",cases);
    if (argc==2) std::printf("%u captured terrain state cases\n",captured(argv[1]));
}
