/* Private MNMPLC01 disk cache. Explicit little-endian bytes; never a C layout.
 * The launcher supplies a build-specific identity and an owned writable path.
 * A sharing conflict or any I/O failure only disables persistence. */
API u32 WIN GetFileSize(HANDLE,u32*);
API int WIN ReadFile(HANDLE,void*,u32,u32*,void*);
API u32 WIN SetFilePointer(HANDLE,i32,i32*,u32);
API int WIN SetEndOfFile(HANDLE);
#define PALETTE_DISK_HEADER 96u
#define PALETTE_DISK_KEY 944u
#define PALETTE_DISK_STRIDE 132096u
#define PALETTE_DISK_MAX (PALETTE_DISK_HEADER+PALETTE_CACHE_SLOTS*PALETTE_DISK_STRIDE)
static HANDLE palette_disk;
static u32 palette_disk_loaded,palette_disk_writes;
static u32 palette_crc_table[256];
static u32 palette_disk_seed;
static void palette_disk_close(void){if(palette_disk){CloseHandle(palette_disk);palette_disk=0;}}
static u32 palette_crc(u32 value,const u8* data,u32 size){
 for(u32 i=0;i<size;++i)value=palette_crc_table[(value^data[i])&255]^(value>>8);
 return value;
}
static int palette_disk_seek(u32 offset){return SetFilePointer(palette_disk,(i32)offset,0,0)==offset;}
static int palette_disk_read(void* data,u32 size){u32 done=0;return ReadFile(palette_disk,data,size,&done,0)&&done==size;}
static int palette_disk_write(const void* data,u32 size){u32 done=0;return WriteFile(palette_disk,data,size,&done,0)&&done==size;}
static void palette_key_encode(u8* out,const struct PaletteCacheKey* key){
 put(out,key->mode);put(out+4,key->count);put(out+8,key->format);put(out+12,key->cw);
 copy(out+16,key->profile,160);copy(out+176,key->rgb,768);
}
static int palette_key_decode(struct PaletteCacheKey* key,const u8* in,u32 bytes){
 key->mode=get(in);key->count=get(in+4);key->format=get(in+8);key->cw=get(in+12);
 copy(key->profile,in+16,160);copy(key->rgb,in+176,768);
 if(key->mode>=4||key->count<2||key->count>256||(key->count&(key->count-1))||
    key->cw>65535||(key->cw&63)!=63)return 0;
 for(u32 i=24;i<40;++i)if(key->profile[i])return 0;
 for(u32 i=64;i<80;++i)if(key->profile[i])return 0;
 return bytes==(key->mode<2?key->count*512-500:(key->count/2)*1024+12);
}
static void palette_disk_save(u32 index,const struct PaletteCacheEntry* cached){
 if(!palette_disk)return;
 u8 head[32]={0},key[PALETTE_DISK_KEY];palette_key_encode(key,&cached->key);
 u32 crc=palette_crc(palette_crc(palette_crc(palette_disk_seed,key,sizeof(key)),cached->powers,16),cached->data,cached->bytes)^0xffffffff;
 u32 offset=PALETTE_DISK_HEADER+index*PALETTE_DISK_STRIDE;
 /* Invalidate before overwriting. Publish the checksum/header only after all
  * body bytes; an interrupted write is an ordinary cache miss next time. */
 if(!palette_disk_seek(offset)||!palette_disk_write(head,sizeof(head))||
    !palette_disk_write(key,sizeof(key))||!palette_disk_write(cached->powers,16)||
    !palette_disk_write(cached->data,cached->bytes)){palette_disk_close();return;}
 copy(head,"MNMPTBL1",8);put(head+8,crc);put(head+12,PALETTE_DISK_KEY);put(head+16,cached->bytes);
 if(!palette_disk_seek(offset)||!palette_disk_write(head,sizeof(head))){palette_disk_close();return;}
 ++palette_disk_writes;
}
static int palette_hex(char value){return value>='0'&&value<='9'?value-'0':value>='a'&&value<='f'?value-'a'+10:-1;}
static void palette_disk_open(void){
 char path[1024],identity[65];u8 expected[PALETTE_DISK_HEADER],actual[PALETTE_DISK_HEADER];
 u32 length=GetEnvironmentVariableA("MNM_PALETTE_CACHE_FILE",path,sizeof(path));
 if(!length||length>=sizeof(path)||GetEnvironmentVariableA("MNM_PALETTE_CACHE_ID",identity,sizeof(identity))!=64)return;
 for(u32 i=0;i<sizeof(expected);++i)((volatile u8*)expected)[i]=0;
 copy(expected,"MNMPLC01",8);put(expected+8,1);put(expected+12,PALETTE_DISK_HEADER);
 put(expected+16,PALETTE_CACHE_SLOTS);put(expected+20,PALETTE_DISK_STRIDE);put(expected+24,PALETTE_DISK_KEY);
 for(u32 i=0;i<32;++i){int a=palette_hex(identity[2*i]),b=palette_hex(identity[2*i+1]);if(a<0||b<0)return;expected[32+i]=(u8)(a*16+b);}
 /* Exclusive access: a second player still has the normal in-memory cache. */
 palette_disk=CreateFileA(path,0xc0000000,0,0,4,0x80,0);
 if(palette_disk==(HANDLE)-1){palette_disk=0;return;}
 u32 high=0,size=GetFileSize(palette_disk,&high);
 if(high||size>PALETTE_DISK_MAX||size<sizeof(actual)||!palette_disk_read(actual,sizeof(actual))||!equal(actual,expected,sizeof(actual))){
  if(!palette_disk_seek(0)||!palette_disk_write(expected,sizeof(expected))||!SetEndOfFile(palette_disk))palette_disk_close();
  size=PALETTE_DISK_HEADER;
 }
 if(!palette_disk)return;
 for(u32 i=0;i<256;++i){u32 crc=i;for(u32 bit=0;bit<8;++bit)crc=(crc>>1)^((0-(crc&1))&0xedb88320);palette_crc_table[i]=crc;}
 palette_disk_seed=palette_crc(0xffffffff,expected,sizeof(expected));
 for(u32 i=0;i<PALETTE_CACHE_SLOTS;++i){
  u32 offset=PALETTE_DISK_HEADER+i*PALETTE_DISK_STRIDE;u8 head[32],key[PALETTE_DISK_KEY],powers[16];struct PaletteCacheKey decoded;
  if(size<offset+32+PALETTE_DISK_KEY+16)break;
  if(!palette_disk_seek(offset)||!palette_disk_read(head,sizeof(head))){palette_disk_close();break;}
  u32 bytes=get(head+16);
  if(!equal(head,"MNMPTBL1",8)||get(head+12)!=PALETTE_DISK_KEY||get(head+20)||get(head+24)||get(head+28)||
     bytes>131084||size<offset+32+PALETTE_DISK_KEY+16+bytes)continue;
  if(!palette_disk_read(key,sizeof(key))||!palette_key_decode(&decoded,key,bytes)||!palette_disk_read(powers,16))continue;
  u8* data=HeapAlloc(GetProcessHeap(),0,bytes);if(!data)continue;
  int complete=palette_disk_read(data,bytes);
  u32 crc=complete?palette_crc(palette_crc(palette_crc(palette_disk_seed,key,sizeof(key)),powers,16),data,bytes)^0xffffffff:0;
  if(!complete||crc!=get(head+8)){HeapFree(GetProcessHeap(),0,data);continue;}
  struct PaletteCacheEntry* entry=palette_cache+i;copy(&entry->key,&decoded,sizeof(decoded));copy(entry->powers,powers,16);
  entry->bytes=bytes;entry->data=data;palette_cache_bytes+=bytes;palette_cache_next=i+1;++palette_disk_loaded;
 }
}
