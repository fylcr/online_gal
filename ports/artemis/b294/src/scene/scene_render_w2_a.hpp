// scene_render_w2_a.hpp — wave-2 scene-render-a 覆盖补缺纯函数模型（C++17，仅标准库）
// 依据 openspec/tools/wasm-work/reviewed-r1/function_ledger.jsonl 台账摘要建模，
// 不追求与 WAT 逐指令一致，仅提供可独立编译、类型安全的纯函数参考实现。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace artemis {
namespace render_w2_a {

// ---- 692: WebGL 绘制/材质批次构建 ----
struct rw_692_node {
    int32_t sort_key; // 节点 +3 字节排序键
    int32_t x0, y0, x1, y1; // 节点包围盒
};
struct rw_692_batch {
    int32_t group_key; // 排序键有符号绝对值分组键
    int32_t min_x, max_x, center_x, width;
};
int32_t rw_692_build_batches(const std::vector<rw_692_node>& nodes,
                             int32_t node_count, int32_t batch_cap,
                             std::vector<rw_692_batch>& out);

// ---- 742: 8 字节元素数组逐个调用回调 466 ----
using rw_742_call466_fn = void (*)(void* item, void* arg);
void rw_742_transform_vec2_array(void* obj, void* arg, rw_742_call466_fn call466);

// ---- 1017: 索引越界检查 + 8 字节条目差值 + 间接缩放写出 ----
int32_t rw_1017_scaled_lookup(uint32_t selector_bits, int32_t index,
                              const std::vector<int64_t>& base_a,
                              const std::vector<int64_t>& base_b,
                              int32_t coef, int32_t divisor, int32_t err_flag,
                              std::vector<int32_t>& out,
                              const std::function<void(int32_t, int32_t)>& fn_obj,
                              const std::function<int32_t(int32_t, int32_t, int32_t)>& fn227);

// ---- 1233: 8 列相邻绝对差平滑 ----
void rw_1233_smooth_columns(const std::vector<int32_t>& samples, int32_t stride,
                            int32_t thresh_pair, int32_t thresh_center,
                            std::vector<int32_t>& acc_up, std::vector<int32_t>& acc_down,
                            std::vector<uint8_t>& out);

// ---- 1263: 0x7fc 缓冲 + 中心 511 项有符号查找表，指针写上下文 +0x28 ----
void rw_1263_build_lookup_table(std::vector<int16_t>& table, std::vector<uint8_t>& ctx);

// ---- 1301: 4 字节条目栈弹出 + 高/低 4 位控制位解码 + 匹配回调 ----
int32_t rw_1301_decode_control_stack(std::vector<int32_t>& stack, size_t& sp,
                                     int32_t count, int32_t target,
                                     const std::function<void(int32_t)>& cb);

// ---- 1471: 水平裁剪线段按 tile 列写出 y 值 ----
int32_t rw_1471_raster_line_tiles(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                  int32_t tile_width, int32_t base_x,
                                  std::vector<int32_t>& y_out, int32_t& err_flag);

// ---- 1866: 选择器条件写入全局表/输出 ----
void rw_1866_apply_selector(uint32_t sel, std::vector<uint8_t>& gtab,
                            int64_t& out_val, int64_t v64);

// ---- 1923: 变换系数 + 定点分量 -> 4 顶点查 1024 字节表写 2 字节 ----
void rw_1923_transform_vertices(const std::vector<int32_t>& coef,
                                const std::vector<int32_t>& comps,
                                const std::vector<uint8_t>& lut,
                                std::vector<uint16_t>& out, int32_t stride);

// ---- 1927: 10x5 定点余弦合成 + 逐行查表写 5 字节 ----
void rw_1927_raster_5col(const std::vector<int32_t>& arr_a,
                         const std::vector<int16_t>& arr_b,
                         const std::vector<uint8_t>& lut,
                         std::vector<uint8_t>& out, const std::vector<int32_t>& offsets);

// ---- 1932: 12 系数两组坐标索引 -> 各写 4 字节 ----
void rw_1932_transform_two_groups(const std::vector<int32_t>& coef12,
                                  const std::vector<uint16_t>& comps,
                                  const std::vector<uint8_t>& lut,
                                  std::vector<uint8_t>& out, int32_t off0, int32_t off1);

// ---- 1945: 8 组 short 系数乘加 -> 11 次查表写 11 字节 ----
void rw_1945_expand_texture_bytes(const std::vector<int16_t>& coef8,
                                  const std::vector<int32_t>& arr,
                                  const std::vector<uint8_t>& lut,
                                  std::vector<uint8_t>& out, int32_t out_off);

// ---- 1950: 2x2 整数块定点乘加 -> 双偏移各写 2 字节 ----
void rw_1950_sample_pair(const std::vector<uint16_t>& p3,
                         const std::vector<int32_t>& block2x2,
                         const std::vector<uint8_t>& lut,
                         std::vector<uint8_t>& out, int32_t off0, int32_t off1);

// ---- 2002: 行缩放（水平字节重复 + 纵向行复制）----
void rw_2002_scale_rows(int32_t rows, int32_t row_bytes, int32_t h_factor,
                        int32_t v_factor, const std::vector<uint8_t>& src,
                        std::vector<uint8_t>& dst);

// ---- 2014: 输出指针数组选项 + 间接四参处理（partial）----
int32_t rw_2014_process_element(int32_t& i6, int32_t& src,
                                const std::vector<int32_t>& out_ptrs,
                                const std::vector<std::function<int32_t(int32_t, int32_t, int32_t, int32_t)>>& ftab,
                                int32_t table_base);

// ---- 2117: 打包 4 字节像素取反加权解包到 4 个行缓冲 ----
void rw_2117_unpack_pixels(int32_t width, int32_t rows,
                           const std::vector<uint8_t>& src,
                           const std::vector<uint32_t>& wtab,
                           std::vector<std::vector<uint8_t>>& rowbuf);

// ---- 2119: 打包 4 字节像素直接加权解包 3 通道（第 4 字节不参与）----
void rw_2119_unpack_pixels(int32_t width, int32_t rows,
                           const std::vector<uint8_t>& src,
                           const std::vector<uint32_t>& wtab,
                           std::vector<std::vector<uint8_t>>& rowbuf);

// ---- 2126: 层描述符遍历/清段/复制 16 位（partial，回调模型）----
int32_t rw_2126_run_layers(int32_t y_begin, int32_t y_end, int32_t x_pos,
                           const std::vector<std::pair<int32_t, int32_t>>& layers,
                           std::vector<int16_t>& dst,
                           const std::function<int32_t(int32_t)>& layer_cb);

// ---- 2233: 双 16 位系数 64 位加权和 -> y 方向定点结果 ----
int32_t rw_2233_y_fixed(int32_t coef_a, int32_t coef_b, int32_t p2, int32_t p3);

// ---- 2276: CHARSET_REGISTRY/ENCODING 查询（partial）----
int32_t rw_2276_query_charset(int32_t& out_code, int32_t& out_enc,
                              const std::function<int32_t(int32_t, int32_t*, int32_t*)>& q1023);

// ---- 4158: 键构造比较 + 属性写回对象字段 ----
void rw_4158_sync_attrs(std::vector<uint8_t>& obj, const std::string& name,
                        int32_t val, const std::string& key_stored,
                        const std::function<int32_t(uint32_t)>& attr_get,
                        std::string& key_out);

// ---- 4164: 12 字节元素容器清空并压入常量对象 ----
struct rw_4164_elem {
    int32_t a, b, c, d;
    int32_t flag; // 元素 +0xb
};
int32_t rw_4164_push_object(std::vector<rw_4164_elem>& cont, int32_t begin,
                            int32_t end, int32_t cap,
                            const std::function<int32_t(int32_t, int32_t, int32_t)>& invoke);

// ---- 4908: 结束指针覆盖校验 + 三值解码写输出对象 ----
int32_t rw_4908_decode_output(const std::vector<uint8_t>& ctx,
                              std::vector<uint8_t>& out_obj,
                              const std::function<int32_t(uint32_t)>& fn681);

} // namespace render_w2_a
} // namespace artemis
