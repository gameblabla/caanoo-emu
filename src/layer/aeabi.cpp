#include "runtime.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>

namespace caanoo {
static float f32(uint32_t v){ float f; std::memcpy(&f,&v,4); return f; }
static uint32_t u32f(float f){ uint32_t v; std::memcpy(&v,&f,4); return v; }
static double f64(uint32_t lo, uint32_t hi){ uint64_t u = uint64_t(lo) | (uint64_t(hi) << 32); double d; std::memcpy(&d,&u,8); return d; }
static void setf64(Runtime &rt, double d){ uint64_t u; std::memcpy(&u,&d,8); rt.setr(0,(uint32_t)u); rt.setr(1,(uint32_t)(u>>32)); }
static int cmpd(double a, double b){ if (std::isnan(a) || std::isnan(b)) return 2; return (a>b) - (a<b); }
static int cmpf(float a, float b){ if (std::isnan(a) || std::isnan(b)) return 2; return (a>b) - (a<b); }
void registerAeabiHostcalls(Runtime &rt) {
    rt.registerHostcall("__aeabi_idiv", [](Runtime&r){ int32_t b=(int32_t)r.r(1); return b? (uint32_t)((int32_t)r.r(0)/b):0; });
    rt.registerHostcall("__aeabi_uidiv", [](Runtime&r){ uint32_t b=r.r(1); return b? r.r(0)/b:0; });
    rt.registerHostcall("__aeabi_idivmod", [](Runtime&r){ int32_t a=(int32_t)r.r(0), b=(int32_t)r.r(1); if(!b){r.setr(1,0);return 0u;} r.setr(1,(uint32_t)(a%b)); return (uint32_t)(a/b); });
    rt.registerHostcall("__aeabi_uidivmod", [](Runtime&r){ uint32_t a=r.r(0), b=r.r(1); if(!b){r.setr(1,0);return 0u;} r.setr(1,a%b); return a/b; });
    rt.registerHostcall("__aeabi_ldivmod", [](Runtime&r){ std::cerr << "warning: __aeabi_ldivmod placeholder\n"; r.setr(2,0); r.setr(3,0); return 0u; });
    rt.registerHostcall("__aeabi_i2f", [](Runtime&r){ return u32f((float)(int32_t)r.r(0)); });
    rt.registerHostcall("__aeabi_ui2f", [](Runtime&r){ return u32f((float)r.r(0)); });
    rt.registerHostcall("__aeabi_f2iz", [](Runtime&r){ return (uint32_t)(int32_t)f32(r.r(0)); });
    rt.registerHostcall("__aeabi_f2uiz", [](Runtime&r){ return (uint32_t)f32(r.r(0)); });
    rt.registerHostcall("__aeabi_fadd", [](Runtime&r){ return u32f(f32(r.r(0))+f32(r.r(1))); });
    rt.registerHostcall("__aeabi_fsub", [](Runtime&r){ return u32f(f32(r.r(0))-f32(r.r(1))); });
    rt.registerHostcall("__aeabi_fmul", [](Runtime&r){ return u32f(f32(r.r(0))*f32(r.r(1))); });
    rt.registerHostcall("__aeabi_fdiv", [](Runtime&r){ return u32f(f32(r.r(0))/f32(r.r(1))); });
    rt.registerHostcall("__aeabi_f2d", [](Runtime&r){ setf64(r, (double)f32(r.r(0))); return r.r(0); });
    rt.registerHostcall("__aeabi_d2f", [](Runtime&r){ return u32f((float)f64(r.r(0),r.r(1))); });
    rt.registerHostcall("__aeabi_i2d", [](Runtime&r){ setf64(r, (double)(int32_t)r.r(0)); return r.r(0); });
    rt.registerHostcall("__aeabi_ui2d", [](Runtime&r){ setf64(r, (double)r.r(0)); return r.r(0); });
    rt.registerHostcall("__aeabi_d2iz", [](Runtime&r){ return (uint32_t)(int32_t)f64(r.r(0),r.r(1)); });
    rt.registerHostcall("__aeabi_d2uiz", [](Runtime&r){ return (uint32_t)f64(r.r(0),r.r(1)); });
    rt.registerHostcall("__aeabi_dadd", [](Runtime&r){ setf64(r, f64(r.r(0),r.r(1)) + f64(r.r(2),r.r(3))); return r.r(0); });
    rt.registerHostcall("__aeabi_dsub", [](Runtime&r){ setf64(r, f64(r.r(0),r.r(1)) - f64(r.r(2),r.r(3))); return r.r(0); });
    rt.registerHostcall("__aeabi_dmul", [](Runtime&r){ setf64(r, f64(r.r(0),r.r(1)) * f64(r.r(2),r.r(3))); return r.r(0); });
    rt.registerHostcall("__aeabi_ddiv", [](Runtime&r){ setf64(r, f64(r.r(0),r.r(1)) / f64(r.r(2),r.r(3))); return r.r(0); });
    rt.registerHostcall("__aeabi_fcmpeq", [](Runtime&r){ return cmpf(f32(r.r(0)),f32(r.r(1)))==0; });
    rt.registerHostcall("__aeabi_fcmpge", [](Runtime&r){ int c=cmpf(f32(r.r(0)),f32(r.r(1))); return c!=2 && c>=0; });
    rt.registerHostcall("__aeabi_fcmpgt", [](Runtime&r){ int c=cmpf(f32(r.r(0)),f32(r.r(1))); return c!=2 && c>0; });
    rt.registerHostcall("__aeabi_fcmple", [](Runtime&r){ int c=cmpf(f32(r.r(0)),f32(r.r(1))); return c!=2 && c<=0; });
    rt.registerHostcall("__aeabi_fcmplt", [](Runtime&r){ int c=cmpf(f32(r.r(0)),f32(r.r(1))); return c!=2 && c<0; });
    rt.registerHostcall("__aeabi_dcmpeq", [](Runtime&r){ return cmpd(f64(r.r(0),r.r(1)), f64(r.r(2),r.r(3)))==0; });
    rt.registerHostcall("__aeabi_dcmpgt", [](Runtime&r){ int c=cmpd(f64(r.r(0),r.r(1)), f64(r.r(2),r.r(3))); return c!=2 && c>0; });
    rt.registerHostcall("__aeabi_dcmplt", [](Runtime&r){ int c=cmpd(f64(r.r(0),r.r(1)), f64(r.r(2),r.r(3))); return c!=2 && c<0; });
    rt.registerHostcall("__aeabi_dcmple", [](Runtime&r){ int c=cmpd(f64(r.r(0),r.r(1)), f64(r.r(2),r.r(3))); return c!=2 && c<=0; });

    // libgcc helper aliases used by some Caanoo/GP2X-era GCC 4.x toolchains.
    // These imports use the same ARM register ABI as the __aeabi_* helpers above,
    // but older games often link directly against the GCC names instead of the
    // EABI names.  Leaving them as auto-generated missing-hostcall stubs corrupts
    // early game state; for example Deicide 3 divides its tick rate before even
    // reaching its title-resource loader.
    rt.registerHostcall("__divsi3", [](Runtime&r){ int32_t b=(int32_t)r.r(1); return b ? (uint32_t)((int32_t)r.r(0)/b) : 0u; });
    rt.registerHostcall("__udivsi3", [](Runtime&r){ uint32_t b=r.r(1); return b ? r.r(0)/b : 0u; });
    rt.registerHostcall("__modsi3", [](Runtime&r){ int32_t b=(int32_t)r.r(1); return b ? (uint32_t)((int32_t)r.r(0)%b) : 0u; });
    rt.registerHostcall("__umodsi3", [](Runtime&r){ uint32_t b=r.r(1); return b ? r.r(0)%b : 0u; });
    auto cmpf32 = [](Runtime&r) -> uint32_t { int c=cmpf(f32(r.r(0)), f32(r.r(1))); return c==2 ? 1u : (uint32_t)(int32_t)c; };
    auto cmpf64 = [](Runtime&r) -> uint32_t { int c=cmpd(f64(r.r(0),r.r(1)), f64(r.r(2),r.r(3))); return c==2 ? 1u : (uint32_t)(int32_t)c; };
    rt.registerHostcall("__eqsf2", cmpf32);
    rt.registerHostcall("__lesf2", cmpf32);
    rt.registerHostcall("__ltsf2", cmpf32);
    rt.registerHostcall("__gesf2", cmpf32);
    rt.registerHostcall("__gtsf2", cmpf32);
    rt.registerHostcall("__nesf2", cmpf32);
    rt.registerHostcall("__eqdf2", cmpf64);
    rt.registerHostcall("__ledf2", cmpf64);
    rt.registerHostcall("__ltdf2", cmpf64);
    rt.registerHostcall("__gedf2", cmpf64);
    rt.registerHostcall("__gtdf2", cmpf64);
    rt.registerHostcall("__nedf2", cmpf64);

    rt.registerHostcall("__floatsisf", [](Runtime&r){ return u32f((float)(int32_t)r.r(0)); });
    rt.registerHostcall("__floatunsisf", [](Runtime&r){ return u32f((float)r.r(0)); });
    rt.registerHostcall("__fixsfsi", [](Runtime&r){ return (uint32_t)(int32_t)f32(r.r(0)); });
    rt.registerHostcall("__fixunssfsi", [](Runtime&r){ return (uint32_t)f32(r.r(0)); });
    rt.registerHostcall("__addsf3", [](Runtime&r){ return u32f(f32(r.r(0))+f32(r.r(1))); });
    rt.registerHostcall("__subsf3", [](Runtime&r){ return u32f(f32(r.r(0))-f32(r.r(1))); });
    rt.registerHostcall("__mulsf3", [](Runtime&r){ return u32f(f32(r.r(0))*f32(r.r(1))); });
    rt.registerHostcall("__divsf3", [](Runtime&r){ return u32f(f32(r.r(0))/f32(r.r(1))); });
    rt.registerHostcall("__floatsidf", [](Runtime&r){ setf64(r, (double)(int32_t)r.r(0)); return r.r(0); });
    rt.registerHostcall("__floatunsidf", [](Runtime&r){ setf64(r, (double)r.r(0)); return r.r(0); });
    rt.registerHostcall("__extendsfdf2", [](Runtime&r){ setf64(r, (double)f32(r.r(0))); return r.r(0); });
    rt.registerHostcall("__truncdfsf2", [](Runtime&r){ return u32f((float)f64(r.r(0),r.r(1))); });
    rt.registerHostcall("__fixdfsi", [](Runtime&r){ return (uint32_t)(int32_t)f64(r.r(0),r.r(1)); });
    rt.registerHostcall("__fixunsdfsi", [](Runtime&r){ return (uint32_t)f64(r.r(0),r.r(1)); });
    rt.registerHostcall("__adddf3", [](Runtime&r){ setf64(r, f64(r.r(0),r.r(1)) + f64(r.r(2),r.r(3))); return r.r(0); });
    rt.registerHostcall("__subdf3", [](Runtime&r){ setf64(r, f64(r.r(0),r.r(1)) - f64(r.r(2),r.r(3))); return r.r(0); });
    rt.registerHostcall("__muldf3", [](Runtime&r){ setf64(r, f64(r.r(0),r.r(1)) * f64(r.r(2),r.r(3))); return r.r(0); });
    rt.registerHostcall("__divdf3", [](Runtime&r){ setf64(r, f64(r.r(0),r.r(1)) / f64(r.r(2),r.r(3))); return r.r(0); });
    rt.registerHostcall("__aeabi_atexit", [](Runtime&){ return 0u; });
    rt.registerHostcall("__aeabi_unwind_cpp_pr0", [](Runtime&){ return 0u; });
    rt.registerHostcall("__aeabi_unwind_cpp_pr1", [](Runtime&){ return 0u; });
}
} // namespace caanoo
