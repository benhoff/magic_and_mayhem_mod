/* Optional numeric scene->Menu observation at the exact World queue entry.
 * Missing Menu/channel never delays or changes the rendering source contract. */
typedef u32 (WIN *OrderLinesFramePeer)(u32,u32,u32,u32,u32);
static OrderLinesFramePeer continuous_order_lines_peer;
static void continuous_order_lines_frame(void){
 if(!continuous_map||!continuous_resident||!continuous_public_bind)return;
 u32 error=GetLastError();
 if(!continuous_order_lines_peer){void* m=GetModuleHandleA("MnmMenu.dll");
  if(m)continuous_order_lines_peer=(OrderLinesFramePeer)GetProcAddress(m,"MenuOrderLinesFrameV2");}
 if(continuous_order_lines_peer)continuous_order_lines_peer(GetCurrentThreadId(),continuous_generation_low,continuous_generation_high,continuous_nonce_low,continuous_nonce_high);
 SetLastError(error);
}
