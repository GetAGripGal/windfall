/*
 * SPDX-FileCopyrightText: Copyright (c) 1993-2024 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: MIT
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */
// The structures that the video engines read and write, for H.264 and HEVC: from nvdec_drv.h and nvenc_drv.h (classes C9B0 and
// C9B7) in github.com/NVIDIA/open-gpu-doc, without the comments and the other codecs. The names of the fields are explained there.
#pragma once
#include <cstdint>

namespace windfall::nvidia::video {

struct nvdec_ecdma_config_s {
    uint32_t ecdma_enable;
    uint16_t ecdma_blk_x_src, ecdma_blk_y_src, ecdma_blk_x_dst, ecdma_blk_y_dst, ref_pic_idx, boundary0_top, boundary0_bottom;
    uint16_t boundary1_left, boundary1_right;
    uint8_t blk_copy_flag, ctb_size;
};

struct nvdec_status_hevc_s {
    uint32_t frame_status_intra_cnt, frame_status_inter_cnt, frame_status_skip_cnt, frame_status_fwd_mvx_cnt;
    uint32_t frame_status_fwd_mvy_cnt, frame_status_bwd_mvx_cnt, frame_status_bwd_mvy_cnt, error_ctb_pos, error_slice_pos;
};

struct nvdec_pass2_otf_ext_s {
    uint32_t ssm_entry_num : 16, ssm_iv_num : 16, real_stream_length, non_slice_data : 16, drm_mode : 7, reserved : 9;
};

struct nvdec_hevc_main10_444_ext_s {
    uint32_t transformSkipRotationEnableFlag : 1, transformSkipContextEnableFlag : 1, intraBlockCopyEnableFlag : 1;
    uint32_t implicitRdpcmEnableFlag : 1, explicitRdpcmEnableFlag : 1, extendedPrecisionProcessingFlag : 1;
    uint32_t intraSmoothingDisabledFlag : 1, highPrecisionOffsetsEnableFlag : 1, fastRiceAdaptationEnableFlag : 1;
    uint32_t cabacBypassAlignmentEnableFlag : 1, sps_444_extension_reserved : 22, log2MaxTransformSkipSize : 4;
    uint32_t crossComponentPredictionEnableFlag : 1, chromaQpAdjustmentEnableFlag : 1, diffCuChromaQpAdjustmentDepth : 2;
    uint32_t chromaQpAdjustmentTableSize : 3, log2SaoOffsetScaleLuma : 3, log2SaoOffsetScaleChroma : 3;
    uint32_t pps_444_extension_reserved : 15;
    int8_t cb_qp_adjustment[6], cr_qp_adjustment[6];
    uint32_t HevcFltAboveOffset, HevcSaoAboveOffset;
};

struct nvdec_hevc_pic_v1_s {
    nvdec_hevc_main10_444_ext_s hevc_main10_444_ext;
    uint32_t sw_skip_start_length : 14, external_ref_mem_dis : 1, error_recovery_start_pos : 2, error_external_mv_en : 1;
    uint32_t reserved0 : 14;
};

struct nvdec_hevc_pic_v2_s {
    uint32_t mv_hevc_enable : 1, nuh_layer_id : 6, default_ref_layers_active_flag : 1, NumDirectRefLayers : 6;
    uint32_t max_one_active_ref_layer_flag : 1, NumActiveRefLayerPics : 6, poc_lsb_not_present_flag : 1, reserved0 : 10;
};

struct nvdec_hevc_pic_v3_s {
    uint32_t slice_decoding_enable : 1, slice_ec_enable : 1, slice_ec_mv_type : 2, err_detected_sw : 1, slice_ec_slice_type : 2;
    uint32_t slice_strm_recfg_en : 1, reserved : 24, HevcSliceEdgeOffset;
};

struct nvdec_hevc_pic_s {
    uint32_t wrapped_session_key[4], wrapped_content_key[4], initialization_vector[4], stream_len, enable_encryption;
    uint32_t key_increment : 6, encryption_mode : 4, key_slot_index : 4, ssm_en : 1, enable_histogram : 1;
    uint32_t enable_substream_decoding : 1, reserved0 : 15, gptimer_timeout_value;
    uint8_t tileformat : 2, gob_height : 3, reserverd_surface_format : 3, sw_start_code_e, disp_output_mode, reserved1;
    uint32_t framestride[2], colMvBuffersize, HevcSaoBufferOffset, HevcBsdCtrlOffset;
    uint16_t pic_width_in_luma_samples, pic_height_in_luma_samples;
    uint32_t chroma_format_idc : 4, bit_depth_luma : 4, bit_depth_chroma : 4, log2_min_luma_coding_block_size : 4;
    uint32_t log2_max_luma_coding_block_size : 4, log2_min_transform_block_size : 4, log2_max_transform_block_size : 4;
    uint32_t reserved2 : 4, max_transform_hierarchy_depth_inter : 3, max_transform_hierarchy_depth_intra : 3, scalingListEnable : 1;
    uint32_t amp_enable_flag : 1, sample_adaptive_offset_enabled_flag : 1, pcm_enabled_flag : 1, pcm_sample_bit_depth_luma : 4;
    uint32_t pcm_sample_bit_depth_chroma : 4, log2_min_pcm_luma_coding_block_size : 4, log2_max_pcm_luma_coding_block_size : 4;
    uint32_t pcm_loop_filter_disabled_flag : 1, sps_temporal_mvp_enabled_flag : 1, strong_intra_smoothing_enabled_flag : 1;
    uint32_t reserved3 : 3, dependent_slice_segments_enabled_flag : 1, output_flag_present_flag : 1, num_extra_slice_header_bits : 3;
    uint32_t sign_data_hiding_enabled_flag : 1, cabac_init_present_flag : 1, num_ref_idx_l0_default_active : 4;
    uint32_t num_ref_idx_l1_default_active : 4, init_qp : 7, constrained_intra_pred_flag : 1, transform_skip_enabled_flag : 1;
    uint32_t cu_qp_delta_enabled_flag : 1, diff_cu_qp_delta_depth : 2, reserved4 : 5;
    int8_t pps_cb_qp_offset, pps_cr_qp_offset, pps_beta_offset, pps_tc_offset;
    uint32_t pps_slice_chroma_qp_offsets_present_flag : 1, weighted_pred_flag : 1, weighted_bipred_flag : 1;
    uint32_t transquant_bypass_enabled_flag : 1, tiles_enabled_flag : 1, entropy_coding_sync_enabled_flag : 1, num_tile_columns : 5;
    uint32_t num_tile_rows : 5, loop_filter_across_tiles_enabled_flag : 1, loop_filter_across_slices_enabled_flag : 1;
    uint32_t deblocking_filter_control_present_flag : 1, deblocking_filter_override_enabled_flag : 1;
    uint32_t pps_deblocking_filter_disabled_flag : 1, lists_modification_present_flag : 1, log2_parallel_merge_level : 3;
    uint32_t slice_segment_header_extension_present_flag : 1, reserved5 : 6;
    uint8_t num_ref_frames, reserved6;
    uint16_t longtermflag;
    uint8_t initreflistidxl0[16], initreflistidxl1[16];
    int16_t RefDiffPicOrderCnts[16];
    uint8_t IDR_picture_flag, RAP_picture_flag, curr_pic_idx, pattern_id;
    uint16_t sw_hdr_skip_length, reserved7;
    nvdec_ecdma_config_s ecdma_cfg;
    uint32_t separate_colour_plane_flag : 1, log2_max_pic_order_cnt_lsb_minus4 : 4, num_short_term_ref_pic_sets : 7;
    uint32_t num_long_term_ref_pics_sps : 6, bBitParsingDisable : 1, num_delta_pocs_of_rps_idx : 8;
    uint32_t long_term_ref_pics_present_flag : 1, reserved_dxva : 4, num_bits_short_term_ref_pics_in_slice;
    nvdec_hevc_pic_v1_s v1;
    nvdec_hevc_pic_v2_s v2;
    nvdec_hevc_pic_v3_s v3;
    nvdec_pass2_otf_ext_s ssm;
};

struct nvdec_pass2_otf_s {
    uint32_t wrapped_session_key[4], wrapped_content_key[4], initialization_vector[4], enable_encryption : 1, key_increment : 6;
    uint32_t encryption_mode : 4, key_slot_index : 4, ssm_en : 1, reserved1 : 16;
};

struct nvdec_display_param_s {
    uint32_t enableTFOutput : 1, VC1MapYFlag : 1, MapYValue : 3, VC1MapUVFlag : 1, MapUVValue : 3, OutStride : 8, TilingFormat : 3;
    uint32_t OutputStructure : 1, reserved0 : 11;
    int32_t OutputTop[2], OutputBottom[2];
    uint32_t enableHistogram : 1, HistogramStartX : 12, HistogramStartY : 12, reserved1 : 7, HistogramEndX : 12, HistogramEndY : 12;
    uint32_t reserved2 : 8;
};

struct nvdec_dpb_entry_s {
    uint32_t index : 7, col_idx : 5, state : 2, is_long_term : 1, not_existing : 1, is_field : 1, top_field_marking : 4;
    uint32_t bottom_field_marking : 4, output_memory_layout : 1, reserved : 6, FieldOrderCnt[2];
    int32_t FrameIdx;
};

struct nvdec_h264_pic_s {
    nvdec_pass2_otf_s encryption_params;
    uint8_t eos[16], explicitEOSPresentFlag, hint_dump_en, reserved0[2];
    uint32_t stream_len, slice_count, mbhist_buffer_size, gptimer_timeout_value;
    int32_t log2_max_pic_order_cnt_lsb_minus4, delta_pic_order_always_zero_flag, frame_mbs_only_flag, PicWidthInMbs;
    int32_t FrameHeightInMbs;
    uint32_t tileFormat : 2, gob_height : 3, reserverd_surface_format : 27;
    int32_t entropy_coding_mode_flag, pic_order_present_flag, num_ref_idx_l0_active_minus1, num_ref_idx_l1_active_minus1;
    int32_t deblocking_filter_control_present_flag, redundant_pic_cnt_present_flag, transform_8x8_mode_flag;
    uint32_t pitch_luma, pitch_chroma, luma_top_offset, luma_bot_offset, luma_frame_offset, chroma_top_offset, chroma_bot_offset;
    uint32_t chroma_frame_offset, HistBufferSize, MbaffFrameFlag : 1, direct_8x8_inference_flag : 1, weighted_pred_flag : 1;
    uint32_t constrained_intra_pred_flag : 1, ref_pic_flag : 1, field_pic_flag : 1, bottom_field_flag : 1, second_field : 1;
    uint32_t log2_max_frame_num_minus4 : 4, chroma_format_idc : 2, pic_order_cnt_type : 2;
    int32_t pic_init_qp_minus26 : 6, chroma_qp_index_offset : 5, second_chroma_qp_index_offset : 5;
    uint32_t weighted_bipred_idc : 2, CurrPicIdx : 7, CurrColIdx : 5, frame_num : 16, frame_surfaces : 1, output_memory_layout : 1;
    int32_t CurrFieldOrderCnt[2];
    nvdec_dpb_entry_s dpb[16];
    uint8_t WeightScale[6][4][4], WeightScale8x8[2][8][8], num_inter_view_refs_lX[2];
    int8_t reserved1[14], inter_view_refidx_lX[2][16];
    uint32_t lossless_ipred8x8_filter_enable : 1, qpprime_y_zero_transform_bypass_flag : 1, reserved2 : 30;
    nvdec_display_param_s displayPara;
    nvdec_pass2_otf_ext_s ssm;
};

struct nvenc_pred_weight_table_s {
    uint32_t luma_log2_weight_denom : 3, chroma_log2_weight_denom : 3, reversed : 26;
    uint8_t luma_weight_l0_flag[16], chroma_weight_l0_flag[16], luma_weight_l1_flag[16], chroma_weight_l1_flag[16];
    int16_t luma_weight_l0[16], luma_offset_l0[16], luma_weight_l1[16], luma_offset_l1[16], chroma_weight_l0[2][16];
    int16_t chroma_offset_l0[2][16], chroma_weight_l1[2][16], chroma_offset_l1[2][16];
};

struct nvenc_h264_surface_cfg_s {
    uint16_t frame_width_minus1, frame_height_minus1, sfc_pitch, sfc_pitch_chroma, sfc_trans_mode, reserved2;
    uint32_t luma_top_frm_offset, luma_bot_offset, chroma_top_frm_offset, chroma_bot_offset, block_height : 7, tiled_16x16 : 1;
    uint32_t memory_mode : 2, nv21_enable : 1, input_bl_mode : 2, reserved : 19;
};

struct nvenc_h264_sps_data_s {
    uint32_t profile_idc : 8, level_idc : 8, chroma_format_idc : 2, pic_order_cnt_type : 2, log2_max_frame_num_minus4 : 4;
    uint32_t log2_max_pic_order_cnt_lsb_minus4 : 4, frame_mbs_only : 1, stereo_mvc_enable : 1, separate_colour_plane_flag : 1;
    uint32_t lossless_qpprime_flag : 1;
};

struct nvenc_h264_pps_data_s {
    uint32_t pic_param_set_id : 8, entropy_coding_mode_flag : 1, num_ref_idx_l0_active_minus1 : 5, num_ref_idx_l1_active_minus1 : 5;
    uint32_t weighted_bipred_idc : 2;
    int32_t pic_init_qp_minus26 : 6, chroma_qp_index_offset : 5, second_chroma_qp_index_offset : 5;
    uint32_t constrained_intra_pred_flag : 1, deblocking_filter_control_present_flag : 1, transform_8x8_mode_flag : 1;
    uint32_t pic_order_present_flag : 1, weighted_pred_flag : 1, reserved0 : 22;
};

struct nvenc_h264_me_hint_cfg_s {
    uint32_t self_temporal_stamp_l0 : 3, self_temporal_stamp_l1 : 3, self_temporal_explicit : 1, self_temporal_search : 1;
    uint32_t self_temporal_refine : 1, self_temporal_enable : 1, coloc_stamp_l0 : 3, coloc_stamp_l1 : 3, coloc_explicit : 1;
    uint32_t coloc_search : 1, coloc_refine : 1, coloc_enable : 1, self_spatial_stamp_l0 : 3, self_spatial_stamp_l1 : 3;
    uint32_t self_spatial_explicit : 1, self_spatial_search : 1, self_spatial_refine : 1, self_spatial_enable : 1, reserved0 : 2;
    uint32_t external_stamp_l0_refidx0_stamp : 3, external_stamp_l0_refidx1_stamp : 3, external_stamp_l0_refidx2_stamp : 3;
    uint32_t external_stamp_l0_refidx3_stamp : 3, external_stamp_l0_refidx4_stamp : 3, external_stamp_l0_refidx5_stamp : 3;
    uint32_t external_stamp_l0_refidx6_stamp : 3, external_stamp_l0_refidx7_stamp : 3, external_stamp_l1_refidx0_stamp : 3;
    uint32_t external_stamp_l1_refidx1_stamp : 3, reserved1 : 2, external_stamp_l1_refidx2_stamp : 3;
    uint32_t external_stamp_l1_refidx3_stamp : 3, external_stamp_l1_refidx4_stamp : 3, external_stamp_l1_refidx5_stamp : 3;
    uint32_t external_stamp_l1_refidx6_stamp : 3, external_stamp_l1_refidx7_stamp : 3, external_explicit : 1, external_search : 1;
    uint32_t external_refine : 1, external_enable : 1, const_mv_stamp_l0 : 3, const_mv_stamp_l1 : 3, const_mv_explicit : 1;
    uint32_t const_mv_search : 1, const_mv_refine : 1, const_mv_enable : 1, stamp_refidx1_stamp : 3, stamp_refidx2_stamp : 3;
    uint32_t stamp_refidx3_stamp : 3, stamp_refidx4_stamp : 3, stamp_refidx5_stamp : 3, stamp_refidx6_stamp : 3;
    uint32_t stamp_refidx7_stamp : 3, reserved2 : 11;
};

struct nvenc_h264_me_const_vec_s {
    uint32_t mvx_frac : 2;
    int32_t mvx_int : 12;
    uint32_t reserved_x : 2, mvy_frac : 2;
    int32_t mvy_int : 10;
    uint32_t reserved_y : 4;
};

struct nvenc_h264_me_stamp_s {
    uint32_t bitmask[2], hor_adjust : 1, ver_adjust : 1, reserved : 30;
};

struct nvenc_h264_me_limit_mv_s {
    uint32_t mv_limit_enable : 1, left_mvx_frac : 2;
    int32_t left_mvx_int : 12;
    uint32_t reserved1 : 1, top_mvy_frac : 2;
    int32_t top_mvy_int : 10;
    uint32_t reserved2 : 4, right_mvx_frac : 2;
    int32_t right_mvx_int : 12;
    uint32_t reserved3 : 2, bottom_mvy_frac : 2;
    int32_t bottom_mvy_int : 10;
    uint32_t reserved4 : 4;
};

struct nvenc_me_tebif_s {
    uint8_t teb_K, teb_N, teb_P, teb_S : 4, teb_mode : 4;
};

struct nvenc_h264_me_control_s {
    uint32_t me_predictor_mode : 1, refinement_mode : 1, lambda_mode : 1, const_lambda : 11, refine_on_search_enable : 1;
    uint32_t me_only_mode : 1, fps_mvcost : 1, sps_mvcost : 1, sps_cost_func : 1, me_icc_mode_mad : 1, sps_filter : 3, mc_filter : 3;
    uint32_t vc1_fastuv_mc : 1, vc1_mc_rnd : 1, mbc_ctrl_arbitor : 2, mv_only_enable : 1, average_mvhint_enable : 1;
    nvenc_h264_me_limit_mv_s limit_mv;
    nvenc_h264_me_hint_cfg_s predsrc;
    nvenc_h264_me_const_vec_s l0_hint, l1_hint, l0_pred, l1_pred;
    nvenc_h264_me_stamp_s shape0, shape1, shape2, shape3, shape4, shape5, shape6, shape7;
    nvenc_me_tebif_s teb_para;
    uint32_t mbc_mb_size : 9, rmvp_source_half_scaled : 1, partDecisionMadeByFPP : 1, penalty_factor_FPP : 6;
    uint32_t spatial_hint_pattern : 4, temporal_hint_pattern : 6, Cu16partDecisionMadeByFPP : 1, sps_mvp_from_fbm : 1;
    uint32_t fbm_select_best_cu16_parttype_num : 3, fbm_op_winner_num_p_frame : 3, fbm_op_winner_num_b_frame_l0 : 3;
    uint32_t fbm_op_winner_num_b_frame_l1 : 3, fbm_select_best_cu32_parttype_num : 3, sps_evaluate_merge_cand_num : 3;
    uint32_t fps_quad_thresh_hold : 10, external_hint_order : 1, coloc_hint_order : 1, reserved1 : 5;
    int16_t ct_threshold;
    uint16_t hint_type0 : 3, hint_type1 : 3, hint_type2 : 3, hint_type3 : 3, hint_type4 : 3, pyramidal_hint_order : 1;
    uint8_t left_hint_delay_N : 4, reserved3 : 4, cu8partDecisionMadeByFPP : 1, fbm_select_best_cu8_parttype_num : 3;
    uint8_t fbm_op_winner_num_p_frame_cu8 : 3, reserved4 : 1, cu64partDecisionMadeByFPP : 1, fbm_select_best_cu64_parttype_num : 3;
    uint8_t reserved5 : 4, reserved[33];
};

struct nvenc_h264_md_control_s {
    uint16_t intra_refresh_cnt, intra_refresh_offs;
    uint32_t intra_luma4x4_mode_enable : 9, intra_luma8x8_mode_enable : 9, intra_luma16x16_mode_enable : 4;
    uint32_t intra_chroma_mode_enable : 4, inter_penalty_factor_for_ip1 : 6, l0_part_16x16_enable : 1, l0_part_16x8_enable : 1;
    uint32_t l0_part_8x16_enable : 1, l0_part_8x8_enable : 1, l0_part_8x4_enable : 1, l0_part_4x8_enable : 1, l0_part_4x4_enable : 1;
    uint32_t l0_part_reserved : 1, l1_part_16x16_enable : 1, l1_part_16x8_enable : 1, l1_part_8x16_enable : 1;
    uint32_t l1_part_8x8_enable : 1, l1_part_reserved : 4, bi_part_16x16_enable : 1, bi_part_16x8_enable : 1;
    uint32_t bi_part_8x16_enable : 1, bi_part_8x8_enable : 1, bi_part_reserved : 4, bdirect_mode : 2, bskip_enable : 1;
    uint32_t pskip_enable : 1, special_reserved : 4;
    int16_t bias_inter_16x16, bias_inter_16x8, bias_inter_8x16, bias_inter_8x8, bias_pskip, bias_bdir, bias_intra_over_inter;
    int16_t bias_intra_16x16, bias_intra_8x8, bias_intra_4x4, bias_intra_most_prob;
    uint16_t mv_cost_bias, intra_nxn_bias_multiplier, intra_most_prob_bias_multiplier;
    int16_t pskip_bias_multiplier, bdirect_bias_multiplier;
    uint16_t pskip_esc_threshold, bdirect_esc_threshold, early_intra_disable_mpeb_threshold, tempmv_wt_spread_threshold;
    uint32_t tempmv_wt_distort_threshold : 16, mv_cost_predictor_control : 1, mv_cost_enable : 1, intra_most_prob_force_on : 1;
    uint32_t early_intra_mode_control : 2, early_intra_mode_type_16x16dc : 1, early_intra_mode_type_16x16h : 1;
    uint32_t early_intra_mode_type_16x16v : 1, early_ip_is_final : 1, chroma_eval_mode : 1, ip_search_mode : 3;
    uint32_t multiply_bias_with_lambda : 1, force_ipcm : 1, early_termination_ip1 : 1;
    int16_t bias_favor_intra_16x16_early;
    uint16_t priority_ipred_type_ip1 : 3, intra_ssd_cnt_4x4 : 4, intra_ssd_cnt_8x8 : 4, intra_ssd_cnt_16x16 : 4;
    uint16_t skip_evaluate_enable : 1;
    uint32_t rdo_level : 3, tu_search_num : 3, luma_residual_zero_eval : 2, num_1div8_lambda_ssd : 7, ofs_mvx_range : 2;
    uint32_t reserved4 : 15;
    int16_t bias_tu_4x4, bias_tu_8x8;
    uint32_t ssim_rdo : 2, calc_ssim : 1, reserved5 : 29, ssd_over_ssim_factor, reserved6[13];
};

struct nvenc_h264_refpic_cmd_s {
    uint32_t reorder_l0_cmd_count : 4, reorder_l1_cmd_count : 4, mmco_cmd_count : 4, no_output_of_prior_pic_flag : 1;
    uint32_t long_term_ref_flag : 1, reserved : 18;
};

struct nvenc_h264_ref_pic_reorder_s {
    uint32_t reordering_of_pic_nums_idc : 3, abs_diff_pic_num_minus1 : 17, long_term_pic_num : 4, abs_diff_view_idx_minus1 : 4;
    uint32_t reserved : 4;
};

struct nvenc_h264_mmco_s {
    uint32_t mmco_cmd_id : 3, difference_of_pic_nums_minus1 : 17, long_term_pic_num : 3, long_term_frame_idx : 3;
    uint32_t max_long_term_frame_idx_plus1 : 4, reserved : 2;
};

struct nvenc_h264_slice_control_s {
    uint32_t num_mb : 19, qp_avr : 8, reserved : 5, slice_tgt_rate;
    int8_t slice_alpha_c0_offset_div2 : 4, slice_beta_offset_div2 : 4;
    uint8_t qp_slice_min;
    uint16_t qp_slice_max : 8, force_intra : 1, disable_deblocking_filter_idc : 2, cabac_init_idc : 2, disable_slice_header : 1;
    uint16_t reserved0 : 2;
    uint32_t num_ref_idx_active_override_flag : 1, num_ref_idx_l0_active_minus1 : 5, num_ref_idx_l1_active_minus1 : 5, reserved1 : 9;
    uint32_t me_control_idx : 4, md_control_idx : 4, q_control_idx : 4, limit_slice_top_boundary : 1, limit_slice_bot_boundary : 1;
    uint32_t limit_slice_left_boundary : 1, limit_slice_right_boundary : 1, ROI_enable : 1, ROI_me_control_idx : 4;
    uint32_t ROI_md_control_idx : 4, ROI_q_control_idx : 4, ROI_qp_delta : 8, wp_control_idx : 4, reserved2 : 3, ROI_top_mbx : 8;
    uint32_t ROI_top_mby : 8, ROI_bot_mbx : 8, ROI_bot_mby : 8;
    nvenc_h264_refpic_cmd_s ref_pic_cmd_cfg;
    nvenc_h264_ref_pic_reorder_s ref_pic_list_reorder_cmd[2][8];
    nvenc_h264_mmco_s mmco_cmd[8];
    uint32_t reserved3;
};

struct nvenc_h264_rc_s {
    uint8_t hrd_type, QP[3], minQP[3], maxQP[3], maxQPD, baseQPD;
    int32_t rhopbi[3], framerate;
    uint32_t buffersize;
    int32_t nal_cpb_size, nal_bitrate, vcl_cpb_size, vcl_bitrate;
    uint32_t gop_length;
    int32_t Np, Bmin, Ravg, R;
    uint8_t ab_alpha, ab_beta;
    uint16_t prev_act;
    uint8_t aqMode : 3, dump_aq_stats : 1, is_emphasis_level : 1, reserve0 : 3, single_frame_VBV, two_pass_rc, rc_class;
    uint8_t first_pass_source_half_scaled, iSizeRatioX, iSizeRatioY, ext_scene_change_flag;
    uint32_t ext_intra_satd;
    uint8_t ext_picture_rc_hints, session_max_qp, reserve[2];
};

struct nvenc_h264_pic_control_s {
    int8_t l0[8], l1[8], temp_dist_l0[8], temp_dist_l1[8];
    int16_t dist_scale_factor[8][8];
    uint32_t diff_pic_order_cnt_zero[2], max_slice_size, max_byte_count_before_resid_zero;
    int32_t delta_pic_order_cnt_bottom;
    uint16_t frame_num, pic_order_cnt_lsb, idr_pic_id, colour_plane_id;
    uint32_t longTermFlag;
    uint8_t num_forced_slices_minus1, num_me_controls_minus1, num_md_controls_minus1, num_q_controls_minus1;
    uint32_t slice_control_offset, me_control_offset, md_control_offset, q_control_offset, hist_buf_size, bitstream_buf_size;
    uint32_t bitstream_start_pos, pic_struct : 2, pic_type : 2, ref_pic_flag : 1, slice_mode : 1, ipcm_rewind_enable : 1;
    uint32_t cabac_zero_word_enable : 1, base_view : 1, priority_id : 6, view_id : 10, temporal_id : 3, anchor_pic_flag : 1;
    uint32_t inter_view_flag : 1, opm_enable : 1, temporal_hint8x8_enable : 1;
    int8_t cur_interview_ref_pic, prev_interview_ref_pic;
    uint8_t codec : 3, e4byteStartCode : 1, qpfifo : 1;
    uint32_t me_candidates_output_struct : 1, me_candidates_output_enable : 1;
    uint8_t medma_output_cost_mode : 1, intraRefreshCount;
    uint32_t mpec_threshold : 30, me_lambda_fifo_enable : 1, me_candidates_rdo_mode : 1, slice_stat_offset, mpec_stat_offset;
    uint32_t wp_control_offset;
    uint8_t num_wp_controls_minus1, b_as_ref : 1, ofs_mode : 2, new_subframe : 1, bit_depth_minus_8 : 4, stripID, strips_in_frame;
    uint16_t slice_encoding_row_start, slice_encoding_row_num;
    uint8_t segment_enable : 1, background_seg : 5, input_sub_sampling : 1, output_sub_sampling : 1, segment_P2, segment_thr;
    uint8_t accurate_skip_mv : 1, intra_sel_4x4_enable : 1;
    uint32_t enable_source_image_padding : 1, luma_padding_mode : 2, chroma_padding_mode : 2, stats_fifo_enable : 1;
    uint32_t chroma_skip_threshold_4x4 : 16, intra_sel_4x4_threshold : 16, aq_stat_offset, act_stat_offset, stats_fifo_offset;
};

struct nvenc_h264_drv_pic_setup_s {
    uint32_t magic;
    nvenc_h264_surface_cfg_s refpic_cfg, input_cfg, outputpic_cfg;
    nvenc_h264_sps_data_s sps_data;
    nvenc_h264_pps_data_s pps_data;
    nvenc_h264_rc_s rate_control;
    nvenc_h264_pic_control_s pic_control;
    nvenc_h264_surface_cfg_s half_scaled_outputpic_cfg;
    uint32_t gpTimer_timeout_val;
};

struct nvenc_h265_surface_cfg_s {
    uint16_t frame_width_minus1, frame_height_minus1, sfc_pitch, sfc_pitch_chroma, sfc_trans_mode, reserved2;
    uint32_t luma_top_frm_offset, luma_bot_offset, chroma_top_frm_offset, chroma_bot_offset, block_height : 7, tiled_16x16 : 1;
    uint32_t memory_mode : 2, nv21_enable : 1, input_bl_mode : 2, reserved : 19;
};

struct nvenc_h265_sps_data_s {
    uint32_t chroma_format_idc : 2, separate_colour_plane_flag : 1, log2_max_pic_order_cnt_lsb_minus4 : 4, min_cu_size : 2;
    uint32_t max_cu_size : 2, min_tu_size : 2, max_tu_size : 2, reserved0 : 1, max_transform_depth_inter : 2;
    uint32_t max_transform_depth_intra : 2, pcm_enabled_flag : 1, pcm_loop_filter_disable_flag : 1;
    uint32_t long_term_ref_pics_present_flag : 1, amp_enabled_flag : 1, strong_intra_smoothing_enabled_flag : 1;
    uint32_t num_short_term_ref_pic_sets : 7, num_long_term_ref_pics_sps : 5, bit_depth_minus_8 : 4;
    uint32_t sample_adaptive_offset_enabled_flag : 1, sps_temporal_mvp_enabled_flag : 1, reserved1 : 21;
};

struct nvenc_h265_pps_data_s {
    uint32_t pic_param_set_id : 8, num_ref_idx_l0_active_minus1 : 5, num_ref_idx_l1_active_minus1 : 5;
    uint32_t constrained_intra_pred_flag : 1, transquant_bypass_enabled_flag : 1, transform_skip_enabled_flag : 1;
    uint32_t deblocking_filter_override_enabled_flag : 1, pps_loop_filter_across_slices_enabled_flag : 1;
    uint32_t cu_qp_delta_enabled_flag : 1, lists_modification_present_flag : 1, output_flag_present_flag : 1;
    uint32_t cabac_init_present_flag : 1, pps_slice_chroma_qp_offsets_present : 1, weighted_pred_flag : 1, weighted_bipred_flag : 1;
    uint32_t reserved : 2;
    int32_t pic_init_qp_minus26 : 6, pps_cb_qp_offset : 5, pps_cr_qp_offset : 5;
    uint32_t dependent_slice_segments_enabled_flag : 1, sign_data_hiding_enabled_flag : 1, diff_cu_qp_delta_depth : 2;
    uint32_t log2_parallel_merge_level_minus2 : 3, num_extra_slice_header_bits : 3;
    int32_t reserved1 : 6;
};

struct nvenc_h265_rc_s {
    uint8_t hrd_type, QP[3], minQP[3], maxQP[3], maxQPD, baseQPD;
    int32_t rhopbi[3], framerate;
    uint32_t buffersize;
    int32_t nal_cpb_size, nal_bitrate, vcl_cpb_size, vcl_bitrate;
    uint32_t gop_length;
    int32_t Np, Bmin, Ravg, R;
    uint8_t ab_alpha, ab_beta;
    uint16_t prev_act;
    uint8_t reserved0, single_frame_vbv, two_pass_rc, rc_class, first_pass_source_half_scaled, i_size_ratio_x, i_size_ratio_y;
    uint8_t aqMode, dump_aq_stats, ext_scene_change_flag, ext_picture_rc_hints, session_max_qp;
    uint32_t ext_intra_satd;
    uint8_t reserved2[8];
};

struct nvenc_h265_strps_s {
    int32_t inter_ref_pic_set_prediction_flag : 1, delta_idx_minus1 : 6, delta_rps_sign : 1, abs_delta_rps_minus1 : 16;
    int32_t reserved : 8;
    uint16_t used_by_curr_pic_flag, use_delta_flag;
    int16_t num_negative_pics, num_positive_pics, delta_poc_s0_minus1[16];
    uint16_t used_by_curr_pic_s0_flag;
    int16_t delta_poc_s1_minus1[16];
    uint16_t used_by_curr_pic_s1_flag;
};

struct nvenc_h265_ltrps_s {
    int32_t num_long_term_sps : 5, num_long_term_pics : 5, reserved0 : 22;
    uint8_t lt_idx_sps[16];
    uint16_t poc_lsb_lt[16], used_by_curr_pic_lt_flag, delta_poc_msb_present_flag;
    int32_t delta_poc_msb_cycle_lt[16];
};

struct nvenc_h265_ref_pic_list_modification_s {
    int32_t NumPocTotalCurr : 5, ref_pic_list_mod_flag_l0 : 1, ref_pic_list_mod_flag_l1 : 1, reserved0 : 25;
    uint8_t list_entry_l0[16], list_entry_l1[16];
};

struct nvenc_mv_hevc_cfg_s {
    uint32_t vps_poc_lsb_not_present_flag : 1, vps_default_ref_layers_active_flag : 1, vps_max_one_active_ref_layer_flag : 1;
    uint32_t vps_num_direct_ref_layers : 6, slh_discardable_flag : 1, slh_cross_layer_bla_flag : 1;
    uint32_t slh_num_active_ref_layer_pics : 6, slh_inter_layer_pred_enabled_flag : 1, slh_num_inter_layer_ref_pics_minus1 : 6;
    uint32_t reserved0 : 8;
    uint8_t slh_inter_layer_pred_layer_idc[8];
};

struct nvenc_h265_pic_control_s {
    int8_t l0[8], l1[8], temp_dist_l0[8], temp_dist_l1[8];
    int16_t dist_scale_factor[8][8];
    uint32_t diff_pic_order_cnt_zero[2], max_slice_size, max_byte_count_before_resid_zero;
    uint16_t no_output_of_prior_pics_flag : 1, pic_output_flag : 1, mode_decision_only_flag : 1, cu_early_terminatiom_enable : 1;
    uint16_t input_sub_sampling : 1, output_sub_sampling : 1, reserved0 : 10, pic_order_cnt_lsb;
    uint8_t num_forced_slices_minus1, num_me_controls_minus1, num_md_controls_minus1, num_q_controls_minus1;
    uint32_t slice_control_offset, me_control_offset, md_control_offset, q_control_offset, hist_buf_size, bitstream_buf_size;
    uint32_t bitstream_start_pos, pic_type : 2, ref_pic_flag : 1, slice_mode : 1, cabac_zero_word_enable : 1, codec : 3;
    uint32_t ceil_log2_pic_size_in_ctbs : 6, sao_luma_mode : 5, sao_chroma_mode : 5, reserved1 : 8, mpec_threshold;
    uint32_t slice_stat_offset, mpec_stat_offset, aq_stat_offset, short_term_ref_pic_set_sps_flag : 1;
    uint32_t short_term_ref_pic_set_idx : 6, e4byteStartCode : 1, nal_unit_type : 6, nuh_layer_id : 6, nuh_temporal_id_plus1 : 3;
    uint32_t qpfifo : 1, enable_source_image_padding : 1, luma_padding_mode : 2, chroma_padding_mode : 2, stats_fifo_enable : 1;
    uint32_t reserved2 : 2;
    nvenc_h265_strps_s short_term_rps;
    nvenc_h265_ltrps_s long_term_rps;
    nvenc_h265_ref_pic_list_modification_s ref_pic_list_modification;
    uint32_t rc_pass2_offset, wp_control_offset;
    uint8_t num_wp_controls_minus1, stripID, strips_in_frame, slice_idx_start;
    uint16_t slice_encoding_row_start, slice_encoding_row_num;
    nvenc_mv_hevc_cfg_s mv_hevc_cfg;
    uint32_t chroma_skip_threshold_4x4 : 16, longTermFlag : 16;
    int8_t poc_entry_l0[8], poc_entry_l1[8];
    uint32_t same_poc[2], act_stat_offset, stats_fifo_offset;
};

struct nvenc_h265_drv_pic_setup_s {
    uint32_t magic;
    nvenc_h265_surface_cfg_s refpic_cfg, input_cfg, outputpic_cfg;
    nvenc_h265_sps_data_s sps_data;
    nvenc_h265_pps_data_s pps_data;
    nvenc_h265_rc_s rate_control;
    nvenc_h265_pic_control_s pic_control;
    nvenc_h265_surface_cfg_s half_scaled_outputpic_cfg;
    uint32_t gpTimer_timeout_val;
    uint8_t reserved[240];
};

struct nvenc_h265_md_control_s {
    uint16_t intra_refresh_cnt, intra_refresh_offs;
    uint32_t h265_intra_luma4x4_mode_enable, h265_intra_luma8x8_mode_enable, h265_intra_luma16x16_mode_enable;
    uint32_t h265_intra_luma32x32_mode_enable, h265_intra_luma64x64_mode_enable, h265_intra_luma_mode_enable_leftbits : 30;
    uint32_t reserved0 : 2;
    uint8_t cu16x16_part_2Nx2N_enable : 1, cu16x16_part_2NxN_enable : 1, cu16x16_part_Nx2N_enable : 1, cu16x16_part_NxN_enable : 1;
    uint8_t cu16x16_part_2NxnU_enable : 1, cu16x16_part_2NxnD_enable : 1, cu16x16_part_nLx2N_enable : 1;
    uint8_t cu16x16_part_nRx2N_enable : 1, cu32x32_part_2Nx2N_enable : 1, cu32x32_part_2NxN_enable : 1;
    uint8_t cu32x32_part_Nx2N_enable : 1, cu32x32_part_NxN_enable : 1, cu32x32_part_2NxnU_enable : 1, cu32x32_part_2NxnD_enable : 1;
    uint8_t cu32x32_part_nLx2N_enable : 1, cu32x32_part_nRx2N_enable : 1, cu64x64_part_2Nx2N_enable : 1;
    uint8_t cu64x64_part_2NxN_enable : 1, cu64x64_part_Nx2N_enable : 1, cu64x64_part_NxN_enable : 1, cu64x64_part_2NxnU_enable : 1;
    uint8_t cu64x64_part_2NxnD_enable : 1, cu64x64_part_nLx2N_enable : 1, cu64x64_part_nRx2N_enable : 1, intra_mode_4x4_enable : 1;
    uint8_t intra_mode_8x8_enable : 1, intra_mode_16x16_enable : 1, intra_mode_32x32_enable : 1, intra_mode_64x64_enable : 1;
    uint8_t priority_ipred_type_ip1 : 3;
    uint32_t h265_intra_chroma_mode_enable : 5, inter_penalty_factor_for_ip1 : 6, tusize_4x4_enable : 1, tusize_8x8_enable : 1;
    uint32_t tusize_16x16_enable : 1, tusize_32x32_enable : 1, intra_tusize_decision : 1, pskip_enable : 1;
    uint32_t tu_search_basedon_pusize : 1, reserved1 : 14;
    int16_t bias_part_2Nx2N, bias_part_2NxN, bias_part_Nx2N, bias_part_NxN, bias_part_2NxnU, bias_part_2NxnD, bias_part_nLx2N;
    int16_t bias_part_nRxN, bias_cusize_8x8, bias_cusize_16x16, bias_cusize_32x32, bias_cusize_64x64, bias_pskip;
    int16_t bias_intra_over_inter, bias_intra_most_prob, bias_qpp, bias_transform_skip;
    uint16_t mv_cost_bias, pskip_esc_threshold, tempmv_wt_spread_threshold;
    uint32_t tempmv_wt_distort_threshold : 16, mv_cost_predictor_control : 1, mv_cost_enable : 1, chroma_eval_mode : 1;
    uint32_t ip_search_mode : 4, multiply_bias_with_lambda : 1, force_ipcm : 1, early_termination_ip1 : 1, tu_search_num_cu16 : 3;
    uint32_t tu_search_num_cu32 : 3, early_termination_mode_ip1;
    int16_t bias_tu_4x4, bias_tu_8x8, bias_tu_16x16, bias_tu_32x32, num_1div8_lambda_ssd : 7, skip_evaluate_enable_cu8 : 1;
    int16_t skip_evaluate_enable_cu16 : 1, skip_evaluate_enable_cu32 : 1, skip_evaluate_enable_cu64 : 1, reserved2 : 1;
    int16_t intra_ssd_cnt_4x4 : 4, intra_ssd_cnt_8x8 : 4, intra_ssd_cnt_16x16 : 4, intra_ssd_cnt_32x32 : 4, rdo_level : 3;
    int16_t reserved3 : 1, bias_skip, bias_intra_32x32, bias_intra_16x16, bias_intra_8x8, bias_intra_4x4;
    uint8_t reserved[22];
};

struct nvenc_h265_slice_control_s {
    uint32_t num_ctus : 19, qp_avr : 8, reserved0 : 5, dependent_slice_segment_flag : 1, slice_type : 2;
    uint32_t five_minus_max_num_merge_cand : 3, cabac_init_flag : 1, deblocking_filter_override_flag : 1;
    uint32_t slice_deblocking_filter_disabled_flag : 1, slice_loop_filter_across_slices_enabled_flag : 1, qp_slice_min : 8;
    uint32_t qp_slice_max : 8, force_intra : 1, slice_sao_luma_flag : 1, slice_sao_chroma_flag : 1, reserved1 : 3;
    int32_t slice_beta_offset_div2 : 4, slice_tc_offset_div2 : 4, slice_cb_qp_offset : 5, slice_cr_qp_offset : 5;
    uint32_t slice_temporal_mvp_enabled_flag : 1, collocated_from_l0_flag : 1, collocated_ref_idx : 5;
    int32_t reserved2 : 7;
    uint32_t num_ref_idx_active_override_flag : 1, num_ref_idx_l0_active_minus1 : 5, num_ref_idx_l1_active_minus1 : 5;
    uint32_t me_control_idx : 4, md_control_idx : 4, q_control_idx : 4, wp_control_idx : 4, reserved3 : 5;
    uint32_t limit_slice_top_boundary : 1, limit_slice_bot_boundary : 1, limit_slice_left_boundary : 1;
    uint32_t limit_slice_right_boundary : 1, ROI_enable : 1, ROI_me_control_idx : 4, ROI_md_control_idx : 4, ROI_q_control_idx : 4;
    uint32_t ROI_qp_delta : 8, reserved4 : 7, ROI_top_mbx : 16, ROI_top_mby : 16, ROI_bot_mbx : 16, ROI_bot_mby : 16;
    uint8_t reserved5[36];
};

struct nvenc_h265_quant_control_s {
    uint16_t qpp_run_vector_4x4, qpp_run_vector_8x8[3];
    uint8_t qpp_luma8x8_cost, qpp_luma16x16_cost, qpp_chroma_cost, qpp_mode : 2, reserved0 : 4;
    uint32_t reserved1;
};

struct nvenc_persistent_state_s {
    int32_t nal_cpb_fullness, vcl_cpb_fullness, Wpbi[3], Whist[3][3], np, nb, t, Rmean, Bavg;
    int16_t average_mvx, average_mvy;
    int32_t prevQS;
    int16_t prevQP, fwdQP;
    uint8_t refQPcol[48], Rcol[48], ref1QP[48];
    uint32_t ext_intra_satd_Hist[2];
    uint8_t ext_scd_Hist, scene_change, qpp_modifier, Ksatd;
    int8_t Werr, WerrI;
    uint8_t avgBf, reserved;
    uint32_t printf_offset;
    uint8_t reserved2[4];
};

struct nvenc_pic_stat_s {
    uint32_t picture_index, error_status : 2, ucode_error_status : 30, total_bit_count, type1_bit_count;
    uint16_t pic_type, num_slices, ave_activity, avgQP;
    uint32_t cycle_count;
    int32_t hrdFullness;
    uint32_t bitstream_start_pos, last_valid_byte_offset;
    uint16_t intra_mb_count, inter_mb_count;
    uint32_t cumulative_intra_cost, cumulative_inter_cost, total_intra_cost, total_inter_cost, complexity;
    int16_t average_mvx, average_mvy;
    uint16_t actual_min_qp_used, actual_max_qp_used;
    uint32_t hw_perf_me_sps, hw_perf_me_fps, hw_perf_mpec_active_cnt, hw_perf_mpeb_active_cnt;
    uint64_t total_dist_ssd;
    uint32_t total_dist_ssim, best_satd_l0, best_satd_l1, reserved[5];
};

} // namespace windfall::nvidia::video
