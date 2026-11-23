kernel void t_fma(global float *o, global const float *a)
{
   uint t = get_global_id(0);
   o[t] = a[t] + a[t + 64] * 3.5f;
}
