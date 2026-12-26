#pragma once
// Synthetic versioned packfiles. No copied retail game data.
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
namespace npc_fixture {
using Blob=std::vector<uint8_t>;
inline void le(Blob& b,size_t at,uint64_t n,size_t width=4){for(size_t i=0;i<width;++i)b.at(at+i)=uint8_t(n>>(8*i));}
inline void ptr(Blob& b,size_t at,size_t to,size_t width){le(b,at,uint64_t(to)-at,width);}
inline void arr(Blob& b,size_t at,uint32_t n,size_t to,size_t width){le(b,at,n);if(n)ptr(b,at+4,to,width);}
inline void ref(Blob& b,size_t at,uint32_t id){le(b,at,id+255,2);le(b,at+2,256,2);}
inline Blob pack(const char* kind,const char* chunk,int ver,int width,const Blob& payload){
    Blob b(28+payload.size());b[0]='P';b[1]='F';le(b,2,width==8?5:1,2);le(b,6,12,2);
    std::memcpy(b.data()+8,kind,4);std::memcpy(b.data()+12,chunk,4);le(b,16,b.size()-20);le(b,20,ver,2);le(b,22,16,2);
    std::memcpy(b.data()+28,payload.data(),payload.size());return b;
}
inline Blob content(uint32_t stride=408){
    constexpr size_t table=136,index=148,fixup=196,data=200;
    Blob b(data+3*stride);arr(b,4+2*12,1,table,8);ptr(b,table,144,8);ref(b,144,101);
    arr(b,4+3*12,3,index,8);arr(b,4+6*12,1,fixup,8);arr(b,4+10*12,3*stride,data,8);
    for(int i=0;i<3;++i){
        uint32_t type=i==1?66:67;
        const size_t p=data+stride*i;
        le(b,index+16*i,type);le(b,index+16*i+4,stride*i);
        le(b,p+16,type);le(b,p+20,123+i);le(b,p+40,700+i);b[p]=uint8_t(1+i);
        if(stride>=404)le(b,p+400,99);
        if(stride>=408)le(b,p+404,i==0?2:1);
    }
    le(b,fixup,48);le(b,data+48,0);return pack("cntc","Main",1,8,b);
}
inline Blob manifest(int w=4){
    Blob b(200);size_t ap=4+w;arr(b,4,2,32,w);arr(b,32,2,64,w);arr(b,32+ap,1,100,w);
    ptr(b,64,140,w);ptr(b,64+w,144,w);ptr(b,100,148,w);ref(b,140,102);ref(b,144,103);ref(b,148,104);le(b,0,2);
    return pack("txtm","txtm",0,w,b);
}
inline Blob voice_map(){Blob b(48);arr(b,0,3,16,4);le(b,16,1);le(b,20,9001);le(b,24,2);le(b,28,9002);le(b,32,1);le(b,36,9003);return pack("txtv","txtv",0,4,b);}
inline Blob banks(){Blob b(100);arr(b,0,2,16,4);arr(b,16,1,40,4);arr(b,24,1,44,4);ptr(b,40,60,4);ptr(b,44,64,4);ref(b,60,105);ref(b,64,106);return pack("ABIX","BIDX",0,4,b);}
inline Blob bank(int ver=2,int w=4,bool standalone=false){
    Blob b(200);size_t f=ver==2?36:24,ap=4+w;size_t p=standalone?0:40;
    if(!standalone)arr(b,ver==2?16:8,2,p,w);
    le(b,p,9001);arr(b,p+f,3,180,w);b[180]=1;b[181]=2;b[182]=3;
    if(!standalone){p+=f+ap;le(b,p,9002);arr(b,p+f,2,185,w);b[185]=7;b[186]=8;}
    return pack(standalone?"ASND":"ABNK",standalone?"ASND":"BKCK",ver,w,b);
}
inline Blob scene(int ver=36,int w=4){
    Blob b(240);size_t ap=4+w,r=8+ap;arr(b,r+4*ap,1,100,w);arr(b,r+3*ap,1,150,w);
    b[100]=1;size_t f=116;if(ver>=35){le(b,f,111,8);f+=8;}le(b,f,222,8);le(b,f+8,333,8);
    le(b,150,777,8);le(b,158,42);le(b,162,9001);arr(b,166,1,200,w);ptr(b,200,220,w);le(b,220,'H',2);le(b,222,'i',2);
    return pack("CINP","CSCN",ver,w,b);
}
inline Blob strings(){Blob b(4+12+8);std::memcpy(b.data(),"strs",4);le(b,4,12,2);b[8]=16;le(b,10,'H',2);le(b,12,'i',2);le(b,16,8,2);le(b,18,1,2);b[20]=7;return b;}
inline Blob localized_strings(){
    // Slot 0 is blank. Slot 1 is a readable name in the second language.
    std::u16string name=u"\u00c9claireur[s]";
    Blob b(10+8+2*name.size());std::memcpy(b.data(),"strs",4);
    le(b,4,6,2);b[8]=16;le(b,10,b.size()-10,2);b[14]=16;
    for(size_t i=0;i<name.size();++i)le(b,16+2*i,name[i],2);
    return b;
}
} // namespace npc_fixture
