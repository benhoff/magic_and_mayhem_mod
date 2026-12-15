#include "palette_effects.hpp"
#include "palette_power.hpp"
#include "terrain_selection.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <type_traits>
namespace mnm::reconstruction {
namespace {
long double effectPower(double base,double power){
 return paletteDarkPower(base,power);
}
int integer(long double v){
 // The original __ftol returns integer-indefinite for unordered/out-of-range.
 if(!std::isfinite(v)||v<std::numeric_limits<int>::min()||v>=2147483648.L)return std::numeric_limits<int>::min();
 return int(v);
}
void profileBounds(const PaletteEffectProfile& p){
 for(double v:{p.stoneReducer,p.stoneSpecalValue,p.stoneDarkest,p.metalReducer,p.metalSpecalValue,p.metalDarkest,p.metalBlueTint,p.metalContrast,p.redTintReducer})
  if(!std::isfinite(v)||v < -1000||v>1000)throw std::invalid_argument("Palette effect profile bounds");
}
template<class Real>
std::array<int,3> desaturate(std::array<int,3> c){
 const Real mean=Real(c[0]+c[1]+c[2])*Real(double(1./3.));
 for(auto& v:c){const Real ch=Real(v);v=integer(ch<=mean?(mean-ch)*Real(.5)+ch:ch-(ch-mean)*Real(.5));}
 return c;
}
template<class Real>
Real roundedProduct(Real a,Real b) {
 if constexpr (std::is_same_v<Real,double>) {
  // The compact precision mode rounds each x87 instruction before the next.
  const volatile double rounded=a*b;
  return rounded;
 }
 return a*b;
}

template<class Real>
std::array<int,3> tint(std::array<int,3> c,unsigned mode,double reducer){
 const auto before=c;const Real sum=Real(c[0]+c[1]+c[2]);
 if(mode==1||mode==9){
  const Real total=sum;
  const auto red=roundedProduct(total,Real(-.4)),green=roundedProduct(total,Real(-.1));
  const double blue=double(roundedProduct(total,Real(.7)));
  c[0]=before[0]?integer(roundedProduct(red,Real(before[0])/total)+before[0]):0;
  c[1]=before[1]?integer(roundedProduct(Real(before[1])/total,green)+before[1]):0;
  if(before[0]||before[1])c[2]=integer(roundedProduct(Real(before[2])/total,Real(blue))+before[2]);
 }else if(mode==2){
  const Real total=sum,half=total*Real(.5);
  const auto part=[&](int channel){return roundedProduct(Real(channel)/total,half);};
  c[2]=before[2]?integer(before[2]-part(before[2])):0;
  c[1]=before[1]?integer(before[1]-part(before[1])):0;
  if(before[1]||before[2]){const auto gain=part(before[0]);c[0]=integer(gain+gain+before[0]);}
 }else if(mode==3){
  const auto half=sum*Real(.5);
  c[2]=before[2]?integer(before[2]-roundedProduct(Real(before[2])/sum,half)):0;
  if(before[1])c[0]=integer(before[0]-roundedProduct(Real(before[0])/sum,half));
  if(before[1]||before[2]){const auto gain=roundedProduct(Real(before[1])/sum,half);c[1]=integer(gain+gain+before[1]);}
 }else if(mode==7){
  const auto gain=roundedProduct(sum,Real(reducer));
  c[0]=integer(roundedProduct(Real(before[0])/sum,gain)+before[0]);
  c[1]=integer(before[1]-roundedProduct(Real(before[1])/sum,gain));
  c[2]=integer(before[2]-roundedProduct(Real(before[2])/sum,gain));
 }
 return c;
}

template<class Real>
PaletteEffectResult buildEffect(const PaletteRgb& rgb,unsigned mode,PaletteShadingConfig c,
 const PaletteEffectProfile& p,bool rgb555){
 if(mode>9||c.count<2||c.count>256||(mode!=0&&mode!=8&&(c.count&(c.count-1))))throw std::invalid_argument("Palette effect mode/count");
 profileBounds(p);PaletteEffectResult result;result.mode=mode;result.originalEntryBytes=mode>=8?4:2;result.source=rgb;
 if(mode==0||mode==8){result.palette=buildShadedPalette(rgb,c,rgb555);if(mode==8)result.palette.tables.resize(result.palette.neutral+1);return result;}
 if(!std::isfinite(c.intensityPower)||!std::isfinite(c.saturationPower)||c.intensityPower<0||c.intensityPower>1000||c.saturationPower<0||c.saturationPower>1000||c.intensityLevel<1||c.intensityLevel>1000||c.saturationLevel<1||c.saturationLevel>1000)throw std::invalid_argument("Palette effect lighting bounds");
 const double intensity=std::pow(c.intensityLevel,c.intensityPower),saturation=std::pow(c.saturationLevel,c.saturationPower);
 if(!std::isfinite(intensity)||!std::isfinite(saturation)||intensity<=0||saturation<=0)throw std::invalid_argument("Palette effect lighting powers");
 std::array<int,256> noise{};
 if(mode==4||mode==5){
  TerrainRegionRandom random(2000);const auto spec=integer(mode==4?p.stoneSpecalValue:p.metalSpecalValue);
  for(auto& v:noise)v=spec==1?1:int(std::int64_t(random.next()&0x7fffffffu)%(std::int64_t(spec)-1)+1);
 }
 if(mode==5){
  int maximum=0;for(const auto& ch:result.source)maximum=std::max(maximum,int(ch[0])+ch[1]+ch[2]);
  const Real middle=Real(maximum)*Real(.5),contrast=Real(p.metalContrast)*Real(.01);
  for(auto& ch:result.source){const int sum=int(ch[0])+ch[1]+ch[2];
   // The original equality path consumes an iteration without advancing its
   // RGB pointer. It revisits this unmodified triple for all remaining slots.
   if(sum==middle)break;
   for(unsigned channel=0;channel<3;++channel){const Real value=Real(ch[channel]);const auto delta=roundedProduct(value,contrast);ch[channel]=std::uint8_t(std::uint32_t(integer(sum<middle?delta+value:value-delta)));}
  }
 }
 auto& out=result.palette;out.neutral=(c.count-1)/2;for(unsigned n=c.count;n<256;n*=2)++out.shift;
 const unsigned half=out.neutral;out.tables.resize(mode==9?half+1:2*half+1);
 const auto pack=[&](std::array<int,3> values){for(auto& v:values)v=std::clamp(v,0,255);return std::uint16_t(rgb555?((values[0]&248)<<7)|((values[1]&248)<<2)|(values[2]>>3):((values[0]&248)<<8)|((values[1]&252)<<3)|(values[2]>>3));};
 for(unsigned table=0;table<out.tables.size();++table){
  Real factor=0;
  if(table<half) {
   const auto difference=(127*half-127*table)/half;
   if constexpr (std::is_same_v<Real,double>)
    factor=std::pow(double(difference),c.intensityPower);
   else
    factor=effectPower(difference,c.intensityPower);
  }
  if(!std::isfinite(factor))throw std::invalid_argument("Palette dark power");
  for(unsigned colour=0;colour<256;++colour){const auto& bytes=result.source[colour];std::array<int,3> input{{bytes[0],bytes[1],bytes[2]}},value=input;
   if(table<half){
    const auto r=roundedProduct(Real(bytes[0]),Real(.3));
    const auto g=roundedProduct(Real(bytes[1]),Real(.59));
    const auto b=roundedProduct(Real(bytes[2]),Real(.11));
    // Metal starts with blue/green; the other effect builders start red/blue.
    const double luminance=double(mode==5?(b+g)+r:(r+b)+g);
    const auto scale=Real(intensity)/(Real(intensity)+factor);
    const auto blend=factor/(Real(saturation)+factor);
    if(mode==6)value=desaturate<Real>(value);
    for(auto& v:value)
      v=v?integer(roundedProduct(scale,roundedProduct(Real(luminance)-v,blend)+v)):0;
   }else if(table>half){for(unsigned channel=0;channel<3;++channel)value[channel]=input[channel]+((255-input[channel])*(table-half))/half;}
   if(mode==6&&table>=half)value=desaturate<Real>(value);
   if(mode==4||mode==5){
    const Real sum=Real(value[0]+value[1]+value[2]),mean=roundedProduct(sum,Real(double(1./3.)));const Real reducer=Real(mode==4?p.stoneReducer:p.metalReducer),darkest=Real(mode==4?p.stoneDarkest:p.metalDarkest);
    const auto adjustment=roundedProduct(roundedProduct(sum,reducer),mean/sum);const auto gray=mode==4?mean-adjustment+Real(noise[colour]):adjustment+mean+Real(noise[colour]);
    const auto clamped=std::min(Real(255),std::max(darkest,gray));const int word=integer(clamped);value={{word,word,mode==5?integer(std::min(Real(255),Real(word)+Real(p.metalBlueTint))):word}};
   }else value=tint<Real>(value,mode,p.redTintReducer);
   out.tables[table][colour]=pack(value);
  }
 }
 return result;
}
}

PaletteEffectResult buildPaletteEffect(const PaletteRgb& rgb,unsigned mode,PaletteShadingConfig c,
 const PaletteEffectProfile& p,bool rgb555,PaletteEffectPrecision precision) {
 if(precision==PaletteEffectPrecision::binary64)
  return buildEffect<double>(rgb,mode,c,p,rgb555);
 return buildEffect<long double>(rgb,mode,c,p,rgb555);
}
}
