// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// CPU fp32 GPT-2-style forward / backward / AdamW.
// Port of llm.c train_gpt2.c (MIT, Karpathy). No OpenMP, no CUDA.
//
// musl expf can hang on this host — softmax uses llmd_expf (same clamp as llama.cc).

#include "src/rooibok/bin/aibox/src/training/llmd.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void* xmalloc(size_t n) {
    void* p = malloc(n);
    if (!p) {
        fprintf(stderr, "llmd: malloc %zu failed\n", n);
        exit(EXIT_FAILURE);
    }
    return p;
}

// Same clamp as llama.cc llama_expf.
static float llmd_expf(float x) {
    if (x > 8.0f) {
        return 2980.9578f;
    }
    if (x < -8.0f) {
        return 0.0f;
    }
    float z = x;
    if (z < 0.0f) {
        z = -z;
    }
    float e = 1.0f + z * (1.0f + z * (0.5f + z * (1.0f / 6.0f + z / 24.0f)));
    if (x < 0.0f) {
        return 1.0f / e;
    }
    return e;
}

static uint32_t rng_u32(uint64_t* state) {
    *state ^= *state >> 12;
    *state ^= *state << 25;
    *state ^= *state >> 27;
    return (uint32_t)((*state * 0x2545F4914F6CDD1Dull) >> 32);
}

static float rng_f32(uint64_t* state) {
    return (rng_u32(state) >> 8) / 16777216.0f;
}

// Box–Muller Gaussian.
static float rng_normal(uint64_t* state) {
    float u1 = rng_f32(state);
    float u2 = rng_f32(state);
    if (u1 < 1e-7f) {
        u1 = 1e-7f;
    }
    return sqrtf(-2.0f * logf(u1)) * cosf(2.0f * (float)M_PI * u2);
}

// ----------------------------------------------------------------------------
// layers
// B = batch, T = time, C = channels, V = vocab, OC = output channels

static void encoder_forward(float* out, int* inp, float* wte, float* wpe, int B, int T, int C) {
    for (int b = 0; b < B; b++) {
        for (int t = 0; t < T; t++) {
            float* out_bt = out + b * T * C + t * C;
            float* wte_ix = wte + inp[b * T + t] * C;
            float* wpe_t = wpe + t * C;
            for (int i = 0; i < C; i++) {
                out_bt[i] = wte_ix[i] + wpe_t[i];
            }
        }
    }
}

static void encoder_backward(float* dwte, float* dwpe, float* dout, int* inp, int B, int T, int C) {
    for (int b = 0; b < B; b++) {
        for (int t = 0; t < T; t++) {
            float* dout_bt = dout + b * T * C + t * C;
            float* dwte_ix = dwte + inp[b * T + t] * C;
            float* dwpe_t = dwpe + t * C;
            for (int i = 0; i < C; i++) {
                float d = dout_bt[i];
                dwte_ix[i] += d;
                dwpe_t[i] += d;
            }
        }
    }
}

static void layernorm_forward(float* out, float* mean, float* rstd, float* inp, float* weight,
                              float* bias, int B, int T, int C) {
    float eps = 1e-5f;
    for (int b = 0; b < B; b++) {
        for (int t = 0; t < T; t++) {
            float* x = inp + b * T * C + t * C;
            float m = 0.0f;
            for (int i = 0; i < C; i++) {
                m += x[i];
            }
            m = m / (float)C;
            float v = 0.0f;
            for (int i = 0; i < C; i++) {
                float xshift = x[i] - m;
                v += xshift * xshift;
            }
            v = v / (float)C;
            float s = 1.0f / sqrtf(v + eps);
            float* out_bt = out + b * T * C + t * C;
            for (int i = 0; i < C; i++) {
                float n = s * (x[i] - m);
                out_bt[i] = n * weight[i] + bias[i];
            }
            mean[b * T + t] = m;
            rstd[b * T + t] = s;
        }
    }
}

static void layernorm_backward(float* dinp, float* dweight, float* dbias, float* dout, float* inp,
                               float* weight, float* mean, float* rstd, int B, int T, int C) {
    for (int b = 0; b < B; b++) {
        for (int t = 0; t < T; t++) {
            float* dout_bt = dout + b * T * C + t * C;
            float* inp_bt = inp + b * T * C + t * C;
            float* dinp_bt = dinp + b * T * C + t * C;
            float mean_bt = mean[b * T + t];
            float rstd_bt = rstd[b * T + t];
            float dnorm_mean = 0.0f;
            float dnorm_norm_mean = 0.0f;
            for (int i = 0; i < C; i++) {
                float norm_bti = (inp_bt[i] - mean_bt) * rstd_bt;
                float dnorm_i = weight[i] * dout_bt[i];
                dnorm_mean += dnorm_i;
                dnorm_norm_mean += dnorm_i * norm_bti;
            }
            dnorm_mean = dnorm_mean / (float)C;
            dnorm_norm_mean = dnorm_norm_mean / (float)C;
            for (int i = 0; i < C; i++) {
                float norm_bti = (inp_bt[i] - mean_bt) * rstd_bt;
                float dnorm_i = weight[i] * dout_bt[i];
                dbias[i] += dout_bt[i];
                dweight[i] += norm_bti * dout_bt[i];
                float dval = dnorm_i - dnorm_mean - norm_bti * dnorm_norm_mean;
                dinp_bt[i] += dval * rstd_bt;
            }
        }
    }
}

static void matmul_forward(float* out, const float* inp, const float* weight, const float* bias,
                           int B, int T, int C, int OC) {
    for (int bt = 0; bt < B * T; bt++) {
        for (int o = 0; o < OC; o++) {
            float val = (bias != NULL) ? bias[o] : 0.0f;
            for (int i = 0; i < C; i++) {
                val += inp[bt * C + i] * weight[o * C + i];
            }
            out[bt * OC + o] = val;
        }
    }
}

static void matmul_backward(float* dinp, float* dweight, float* dbias, const float* dout,
                            const float* inp, const float* weight, int B, int T, int C, int OC) {
    for (int b = 0; b < B; b++) {
        for (int t = 0; t < T; t++) {
            const float* dout_bt = dout + b * T * OC + t * OC;
            float* dinp_bt = dinp + b * T * C + t * C;
            for (int o = 0; o < OC; o++) {
                const float* wrow = weight + o * C;
                float d = dout_bt[o];
                for (int i = 0; i < C; i++) {
                    dinp_bt[i] += wrow[i] * d;
                }
            }
        }
    }
    for (int o = 0; o < OC; o++) {
        for (int b = 0; b < B; b++) {
            for (int t = 0; t < T; t++) {
                const float* dout_bt = dout + b * T * OC + t * OC;
                const float* inp_bt = inp + b * T * C + t * C;
                float* dwrow = dweight + o * C;
                float d = dout_bt[o];
                if (dbias != NULL) {
                    dbias[o] += d;
                }
                for (int i = 0; i < C; i++) {
                    dwrow[i] += inp_bt[i] * d;
                }
            }
        }
    }
}

static void attention_forward(float* out, float* preatt, float* att, float* inp, int B, int T,
                              int C, int NH) {
    int C3 = C * 3;
    int hs = C / NH;
    float scale = 1.0f / sqrtf((float)hs);
    for (int b = 0; b < B; b++) {
        for (int t = 0; t < T; t++) {
            for (int h = 0; h < NH; h++) {
                float* query_t = inp + b * T * C3 + t * C3 + h * hs;
                float* preatt_bth = preatt + b * NH * T * T + h * T * T + t * T;
                float* att_bth = att + b * NH * T * T + h * T * T + t * T;
                float maxval = -10000.0f;
                for (int t2 = 0; t2 <= t; t2++) {
                    float* key_t2 = inp + b * T * C3 + t2 * C3 + h * hs + C;
                    float val = 0.0f;
                    for (int i = 0; i < hs; i++) {
                        val += query_t[i] * key_t2[i];
                    }
                    val *= scale;
                    if (val > maxval) {
                        maxval = val;
                    }
                    preatt_bth[t2] = val;
                }
                float expsum = 0.0f;
                for (int t2 = 0; t2 <= t; t2++) {
                    float expv = llmd_expf(preatt_bth[t2] - maxval);
                    expsum += expv;
                    att_bth[t2] = expv;
                }
                float expsum_inv = expsum == 0.0f ? 0.0f : 1.0f / expsum;
                for (int t2 = 0; t2 < T; t2++) {
                    att_bth[t2] = (t2 <= t) ? att_bth[t2] * expsum_inv : 0.0f;
                }
                float* out_bth = out + b * T * C + t * C + h * hs;
                for (int i = 0; i < hs; i++) {
                    out_bth[i] = 0.0f;
                }
                for (int t2 = 0; t2 <= t; t2++) {
                    float* value_t2 = inp + b * T * C3 + t2 * C3 + h * hs + C * 2;
                    float a = att_bth[t2];
                    for (int i = 0; i < hs; i++) {
                        out_bth[i] += a * value_t2[i];
                    }
                }
            }
        }
    }
}

static void attention_backward(float* dinp, float* dpreatt, float* datt, float* dout, float* inp,
                               float* att, int B, int T, int C, int NH) {
    int C3 = C * 3;
    int hs = C / NH;
    float scale = 1.0f / sqrtf((float)hs);
    for (int b = 0; b < B; b++) {
        for (int t = 0; t < T; t++) {
            for (int h = 0; h < NH; h++) {
                float* att_bth = att + b * NH * T * T + h * T * T + t * T;
                float* datt_bth = datt + b * NH * T * T + h * T * T + t * T;
                float* dpreatt_bth = dpreatt + b * NH * T * T + h * T * T + t * T;
                float* dquery_t = dinp + b * T * C3 + t * C3 + h * hs;
                float* query_t = inp + b * T * C3 + t * C3 + h * hs;
                float* dout_bth = dout + b * T * C + t * C + h * hs;
                for (int t2 = 0; t2 <= t; t2++) {
                    float* value_t2 = inp + b * T * C3 + t2 * C3 + h * hs + C * 2;
                    float* dvalue_t2 = dinp + b * T * C3 + t2 * C3 + h * hs + C * 2;
                    for (int i = 0; i < hs; i++) {
                        datt_bth[t2] += value_t2[i] * dout_bth[i];
                        dvalue_t2[i] += att_bth[t2] * dout_bth[i];
                    }
                }
                for (int t2 = 0; t2 <= t; t2++) {
                    for (int t3 = 0; t3 <= t; t3++) {
                        float indicator = t2 == t3 ? 1.0f : 0.0f;
                        float local_derivative = att_bth[t2] * (indicator - att_bth[t3]);
                        dpreatt_bth[t3] += local_derivative * datt_bth[t2];
                    }
                }
                for (int t2 = 0; t2 <= t; t2++) {
                    float* key_t2 = inp + b * T * C3 + t2 * C3 + h * hs + C;
                    float* dkey_t2 = dinp + b * T * C3 + t2 * C3 + h * hs + C;
                    for (int i = 0; i < hs; i++) {
                        dquery_t[i] += key_t2[i] * dpreatt_bth[t2] * scale;
                        dkey_t2[i] += query_t[i] * dpreatt_bth[t2] * scale;
                    }
                }
            }
        }
    }
}

#define GELU_SCALING_FACTOR sqrtf(2.0f / (float)M_PI)

static void gelu_forward(float* out, float* inp, int N) {
    for (int i = 0; i < N; i++) {
        float x = inp[i];
        float cube = 0.044715f * x * x * x;
        out[i] = 0.5f * x * (1.0f + tanhf(GELU_SCALING_FACTOR * (x + cube)));
    }
}

static void gelu_backward(float* dinp, float* inp, float* dout, int N) {
    for (int i = 0; i < N; i++) {
        float x = inp[i];
        float cube = 0.044715f * x * x * x;
        float tanh_arg = GELU_SCALING_FACTOR * (x + cube);
        float tanh_out = tanhf(tanh_arg);
        float coshf_out = coshf(tanh_arg);
        float sech_out = 1.0f / (coshf_out * coshf_out);
        float local_grad =
            0.5f * (1.0f + tanh_out) +
            x * 0.5f * sech_out * GELU_SCALING_FACTOR * (1.0f + 3.0f * 0.044715f * x * x);
        dinp[i] += local_grad * dout[i];
    }
}

static void residual_forward(float* out, float* inp1, float* inp2, int N) {
    for (int i = 0; i < N; i++) {
        out[i] = inp1[i] + inp2[i];
    }
}

static void residual_backward(float* dinp1, float* dinp2, float* dout, int N) {
    for (int i = 0; i < N; i++) {
        dinp1[i] += dout[i];
        dinp2[i] += dout[i];
    }
}

static void softmax_forward(float* probs, float* logits, int B, int T, int V, int Vp) {
    for (int b = 0; b < B; b++) {
        for (int t = 0; t < T; t++) {
            float* logits_bt = logits + b * T * Vp + t * Vp;
            float* probs_bt = probs + b * T * Vp + t * Vp;
            float maxval = logits_bt[0];
            for (int i = 1; i < V; i++) {
                if (logits_bt[i] > maxval) {
                    maxval = logits_bt[i];
                }
            }
            float sum = 0.0f;
            for (int i = 0; i < V; i++) {
                probs_bt[i] = llmd_expf(logits_bt[i] - maxval);
                sum += probs_bt[i];
            }
            for (int i = 0; i < V; i++) {
                probs_bt[i] /= sum;
            }
            for (int i = V; i < Vp; i++) {
                probs_bt[i] = 0.0f;
            }
        }
    }
}

static void crossentropy_forward(float* losses, float* probs, int* targets, int B, int T, int Vp) {
    for (int b = 0; b < B; b++) {
        for (int t = 0; t < T; t++) {
            float* probs_bt = probs + b * T * Vp + t * Vp;
            int ix = targets[b * T + t];
            float p = probs_bt[ix];
            if (p < 1e-10f) {
                p = 1e-10f;
            }
            losses[b * T + t] = -logf(p);
        }
    }
}

static void crossentropy_softmax_backward(float* dlogits, float* dlosses, float* probs,
                                          int* targets, int B, int T, int V, int Vp) {
    for (int b = 0; b < B; b++) {
        for (int t = 0; t < T; t++) {
            float* dlogits_bt = dlogits + b * T * Vp + t * Vp;
            float* probs_bt = probs + b * T * Vp + t * Vp;
            float dloss = dlosses[b * T + t];
            int ix = targets[b * T + t];
            for (int i = 0; i < V; i++) {
                float indicator = i == ix ? 1.0f : 0.0f;
                dlogits_bt[i] += (probs_bt[i] - indicator) * dloss;
            }
        }
    }
}

// ----------------------------------------------------------------------------
// sizes / malloc

void gpt_fill_parameter_sizes(size_t* param_sizes, GPTConfig config) {
    size_t Vp = (size_t)config.padded_vocab_size;
    size_t C = (size_t)config.channels;
    size_t maxT = (size_t)config.max_seq_len;
    size_t L = (size_t)config.num_layers;
    param_sizes[0] = Vp * C;
    param_sizes[1] = maxT * C;
    param_sizes[2] = L * C;
    param_sizes[3] = L * C;
    param_sizes[4] = L * (3 * C) * C;
    param_sizes[5] = L * (3 * C);
    param_sizes[6] = L * C * C;
    param_sizes[7] = L * C;
    param_sizes[8] = L * C;
    param_sizes[9] = L * C;
    param_sizes[10] = L * (4 * C) * C;
    param_sizes[11] = L * (4 * C);
    param_sizes[12] = L * C * (4 * C);
    param_sizes[13] = L * C;
    param_sizes[14] = C;
    param_sizes[15] = C;
}

void gpt_fill_activation_sizes(size_t* act_sizes, GPTConfig config, int B, int T) {
    size_t C = (size_t)config.channels;
    size_t NH = (size_t)config.num_heads;
    size_t L = (size_t)config.num_layers;
    size_t Vp = (size_t)config.padded_vocab_size;
    size_t b = (size_t)B;
    size_t t = (size_t)T;
    act_sizes[0] = b * t * C;
    act_sizes[1] = L * b * t * C;
    act_sizes[2] = L * b * t;
    act_sizes[3] = L * b * t;
    act_sizes[4] = L * b * t * 3 * C;
    act_sizes[5] = L * b * t * C;
    act_sizes[6] = L * b * NH * t * t;
    act_sizes[7] = L * b * NH * t * t;
    act_sizes[8] = L * b * t * C;
    act_sizes[9] = L * b * t * C;
    act_sizes[10] = L * b * t * C;
    act_sizes[11] = L * b * t;
    act_sizes[12] = L * b * t;
    act_sizes[13] = L * b * t * 4 * C;
    act_sizes[14] = L * b * t * 4 * C;
    act_sizes[15] = L * b * t * C;
    act_sizes[16] = L * b * t * C;
    act_sizes[17] = b * t * C;
    act_sizes[18] = b * t;
    act_sizes[19] = b * t;
    act_sizes[20] = b * t * Vp;
    act_sizes[21] = b * t * Vp;
    act_sizes[22] = b * t;
}

size_t gpt_count(const size_t* sizes, int n) {
    size_t s = 0;
    for (int i = 0; i < n; i++) {
        s += sizes[i];
    }
    return s;
}

size_t gpt_train_bytes(size_t num_parameters, size_t num_activations) {
    return (4 * num_parameters + 2 * num_activations) * sizeof(float);
}

static float* malloc_and_point_parameters(ParameterTensors* params, size_t* param_sizes) {
    size_t num_parameters = gpt_count(param_sizes, LLMD_NUM_PARAMETER_TENSORS);
    float* params_memory = (float*)xmalloc(num_parameters * sizeof(float));
    float** ptrs[] = {&params->wte,      &params->wpe,      &params->ln1w,     &params->ln1b,
                      &params->qkvw,     &params->qkvb,     &params->attprojw, &params->attprojb,
                      &params->ln2w,     &params->ln2b,     &params->fcw,      &params->fcb,
                      &params->fcprojw,  &params->fcprojb,  &params->lnfw,     &params->lnfb};
    float* it = params_memory;
    for (int i = 0; i < LLMD_NUM_PARAMETER_TENSORS; i++) {
        *(ptrs[i]) = it;
        it += param_sizes[i];
    }
    return params_memory;
}

static float* malloc_and_point_activations(ActivationTensors* acts, size_t* act_sizes) {
    size_t num_activations = gpt_count(act_sizes, LLMD_NUM_ACTIVATION_TENSORS);
    float* acts_memory = (float*)xmalloc(num_activations * sizeof(float));
    float** ptrs[] = {&acts->encoded,   &acts->ln1,      &acts->ln1_mean, &acts->ln1_rstd,
                      &acts->qkv,       &acts->atty,     &acts->preatt,   &acts->att,
                      &acts->attproj,   &acts->residual2,&acts->ln2,      &acts->ln2_mean,
                      &acts->ln2_rstd,  &acts->fch,      &acts->fch_gelu, &acts->fcproj,
                      &acts->residual3, &acts->lnf,      &acts->lnf_mean, &acts->lnf_rstd,
                      &acts->logits,    &acts->probs,    &acts->losses};
    float* it = acts_memory;
    for (int i = 0; i < LLMD_NUM_ACTIVATION_TENSORS; i++) {
        *(ptrs[i]) = it;
        it += act_sizes[i];
    }
    return acts_memory;
}

int gpt_init(GPT* model, GPTConfig config, int B, int T, uint64_t rng_seed) {
    memset(model, 0, sizeof(*model));
    if (config.num_heads <= 0 || config.channels % config.num_heads != 0) {
        fprintf(stderr, "llmd: channels must be divisible by num_heads\n");
        return -1;
    }
    if (T > config.max_seq_len) {
        fprintf(stderr, "llmd: T=%d > max_seq_len=%d\n", T, config.max_seq_len);
        return -1;
    }
    model->config = config;
    gpt_fill_parameter_sizes(model->param_sizes, config);
    gpt_fill_activation_sizes(model->act_sizes, config, B, T);
    model->num_parameters = gpt_count(model->param_sizes, LLMD_NUM_PARAMETER_TENSORS);
    model->num_activations = gpt_count(model->act_sizes, LLMD_NUM_ACTIVATION_TENSORS);
    size_t need = gpt_train_bytes(model->num_parameters, model->num_activations);
    if (need > LLMD_MAX_TRAIN_BYTES) {
        fprintf(stderr,
                "llmd: train workspace %zu bytes > cap %u (host is 512 MiB; shrink L/C/T/V)\n",
                need, LLMD_MAX_TRAIN_BYTES);
        return -1;
    }

    model->params_memory = malloc_and_point_parameters(&model->params, model->param_sizes);
    uint64_t rng = rng_seed ? rng_seed : 1337ull;
    float scale = 0.02f;
    for (size_t i = 0; i < model->num_parameters; i++) {
        model->params_memory[i] = scale * rng_normal(&rng);
    }

    model->acts_memory = malloc_and_point_activations(&model->acts, model->act_sizes);
    model->grads_memory = malloc_and_point_parameters(&model->grads, model->param_sizes);
    model->grads_acts_memory = malloc_and_point_activations(&model->grads_acts, model->act_sizes);
    model->m_memory = (float*)calloc(model->num_parameters, sizeof(float));
    model->v_memory = (float*)calloc(model->num_parameters, sizeof(float));
    if (!model->m_memory || !model->v_memory) {
        fprintf(stderr, "llmd: calloc Adam state failed\n");
        gpt_free(model);
        return -1;
    }
    model->inputs = (int*)xmalloc((size_t)B * (size_t)T * sizeof(int));
    model->targets = (int*)xmalloc((size_t)B * (size_t)T * sizeof(int));
    model->batch_size = B;
    model->seq_len = T;
    model->mean_loss = -1.0f;
    gpt_zero_grad(model);
    return 0;
}

void gpt_forward(GPT* model, int* inputs, int* targets, size_t B, size_t T) {
    if (model->params_memory == NULL) {
        fprintf(stderr, "llmd: model not initialized\n");
        exit(EXIT_FAILURE);
    }
    size_t V = (size_t)model->config.vocab_size;
    size_t Vp = (size_t)model->config.padded_vocab_size;
    size_t L = (size_t)model->config.num_layers;
    size_t NH = (size_t)model->config.num_heads;
    size_t C = (size_t)model->config.channels;
    if ((int)B != model->batch_size || (int)T != model->seq_len) {
        fprintf(stderr, "llmd: B/T changed after init\n");
        exit(EXIT_FAILURE);
    }
    for (size_t i = 0; i < B * T; i++) {
        if (inputs[i] < 0 || (size_t)inputs[i] >= V) {
            fprintf(stderr, "llmd: bad input token %d\n", inputs[i]);
            exit(EXIT_FAILURE);
        }
        if (targets != NULL && (targets[i] < 0 || (size_t)targets[i] >= V)) {
            fprintf(stderr, "llmd: bad target token %d\n", targets[i]);
            exit(EXIT_FAILURE);
        }
    }
    memcpy(model->inputs, inputs, B * T * sizeof(int));
    if (targets != NULL) {
        memcpy(model->targets, targets, B * T * sizeof(int));
    }

    ParameterTensors params = model->params;
    ActivationTensors acts = model->acts;
    encoder_forward(acts.encoded, inputs, params.wte, params.wpe, (int)B, (int)T, (int)C);
    for (int l = 0; l < (int)L; l++) {
        float* residual = l == 0 ? acts.encoded : acts.residual3 + (l - 1) * B * T * C;
        float* l_ln1w = params.ln1w + l * C;
        float* l_ln1b = params.ln1b + l * C;
        float* l_qkvw = params.qkvw + l * 3 * C * C;
        float* l_qkvb = params.qkvb + l * 3 * C;
        float* l_attprojw = params.attprojw + l * C * C;
        float* l_attprojb = params.attprojb + l * C;
        float* l_ln2w = params.ln2w + l * C;
        float* l_ln2b = params.ln2b + l * C;
        float* l_fcw = params.fcw + l * 4 * C * C;
        float* l_fcb = params.fcb + l * 4 * C;
        float* l_fcprojw = params.fcprojw + l * C * 4 * C;
        float* l_fcprojb = params.fcprojb + l * C;
        float* l_ln1 = acts.ln1 + l * B * T * C;
        float* l_ln1_mean = acts.ln1_mean + l * B * T;
        float* l_ln1_rstd = acts.ln1_rstd + l * B * T;
        float* l_qkv = acts.qkv + l * B * T * 3 * C;
        float* l_atty = acts.atty + l * B * T * C;
        float* l_preatt = acts.preatt + l * B * NH * T * T;
        float* l_att = acts.att + l * B * NH * T * T;
        float* l_attproj = acts.attproj + l * B * T * C;
        float* l_residual2 = acts.residual2 + l * B * T * C;
        float* l_ln2 = acts.ln2 + l * B * T * C;
        float* l_ln2_mean = acts.ln2_mean + l * B * T;
        float* l_ln2_rstd = acts.ln2_rstd + l * B * T;
        float* l_fch = acts.fch + l * B * T * 4 * C;
        float* l_fch_gelu = acts.fch_gelu + l * B * T * 4 * C;
        float* l_fcproj = acts.fcproj + l * B * T * C;
        float* l_residual3 = acts.residual3 + l * B * T * C;
        layernorm_forward(l_ln1, l_ln1_mean, l_ln1_rstd, residual, l_ln1w, l_ln1b, (int)B, (int)T,
                          (int)C);
        matmul_forward(l_qkv, l_ln1, l_qkvw, l_qkvb, (int)B, (int)T, (int)C, (int)(3 * C));
        attention_forward(l_atty, l_preatt, l_att, l_qkv, (int)B, (int)T, (int)C, (int)NH);
        matmul_forward(l_attproj, l_atty, l_attprojw, l_attprojb, (int)B, (int)T, (int)C, (int)C);
        residual_forward(l_residual2, residual, l_attproj, (int)(B * T * C));
        layernorm_forward(l_ln2, l_ln2_mean, l_ln2_rstd, l_residual2, l_ln2w, l_ln2b, (int)B,
                          (int)T, (int)C);
        matmul_forward(l_fch, l_ln2, l_fcw, l_fcb, (int)B, (int)T, (int)C, (int)(4 * C));
        gelu_forward(l_fch_gelu, l_fch, (int)(B * T * 4 * C));
        matmul_forward(l_fcproj, l_fch_gelu, l_fcprojw, l_fcprojb, (int)B, (int)T, (int)(4 * C),
                       (int)C);
        residual_forward(l_residual3, l_residual2, l_fcproj, (int)(B * T * C));
    }
    float* residual = acts.residual3 + (L - 1) * B * T * C;
    layernorm_forward(acts.lnf, acts.lnf_mean, acts.lnf_rstd, residual, params.lnfw, params.lnfb,
                      (int)B, (int)T, (int)C);
    matmul_forward(acts.logits, acts.lnf, params.wte, NULL, (int)B, (int)T, (int)C, (int)Vp);
    softmax_forward(acts.probs, acts.logits, (int)B, (int)T, (int)V, (int)Vp);
    if (targets != NULL) {
        crossentropy_forward(model->acts.losses, model->acts.probs, targets, (int)B, (int)T,
                             (int)Vp);
        float mean_loss = 0.0f;
        for (size_t i = 0; i < B * T; i++) {
            mean_loss += model->acts.losses[i];
        }
        model->mean_loss = mean_loss / (float)(B * T);
    } else {
        model->mean_loss = -1.0f;
    }
}

void gpt_zero_grad(GPT* model) {
    if (model->grads_memory != NULL) {
        memset(model->grads_memory, 0, model->num_parameters * sizeof(float));
    }
    if (model->grads_acts_memory != NULL) {
        memset(model->grads_acts_memory, 0, model->num_activations * sizeof(float));
    }
}

void gpt_backward(GPT* model) {
    if (model->mean_loss == -1.0f) {
        fprintf(stderr, "llmd: must forward with targets before backward\n");
        exit(EXIT_FAILURE);
    }
    size_t B = (size_t)model->batch_size;
    size_t T = (size_t)model->seq_len;
    size_t V = (size_t)model->config.vocab_size;
    size_t Vp = (size_t)model->config.padded_vocab_size;
    size_t L = (size_t)model->config.num_layers;
    size_t NH = (size_t)model->config.num_heads;
    size_t C = (size_t)model->config.channels;
    ParameterTensors params = model->params;
    ParameterTensors grads = model->grads;
    ActivationTensors acts = model->acts;
    ActivationTensors grads_acts = model->grads_acts;

    float dloss_mean = 1.0f / (float)(B * T);
    for (size_t i = 0; i < B * T; i++) {
        grads_acts.losses[i] = dloss_mean;
    }
    crossentropy_softmax_backward(grads_acts.logits, grads_acts.losses, acts.probs, model->targets,
                                  (int)B, (int)T, (int)V, (int)Vp);
    matmul_backward(grads_acts.lnf, grads.wte, NULL, grads_acts.logits, acts.lnf, params.wte,
                    (int)B, (int)T, (int)C, (int)Vp);
    float* residual = acts.residual3 + (L - 1) * B * T * C;
    float* dresidual = grads_acts.residual3 + (L - 1) * B * T * C;
    layernorm_backward(dresidual, grads.lnfw, grads.lnfb, grads_acts.lnf, residual, params.lnfw,
                       acts.lnf_mean, acts.lnf_rstd, (int)B, (int)T, (int)C);
    for (int l = (int)L - 1; l >= 0; l--) {
        residual = l == 0 ? acts.encoded : acts.residual3 + (l - 1) * B * T * C;
        dresidual = l == 0 ? grads_acts.encoded : grads_acts.residual3 + (l - 1) * B * T * C;
        float* l_ln1w = params.ln1w + l * C;
        float* l_qkvw = params.qkvw + l * 3 * C * C;
        float* l_attprojw = params.attprojw + l * C * C;
        float* l_ln2w = params.ln2w + l * C;
        float* l_fcw = params.fcw + l * 4 * C * C;
        float* l_fcprojw = params.fcprojw + l * C * 4 * C;
        float* dl_ln1w = grads.ln1w + l * C;
        float* dl_ln1b = grads.ln1b + l * C;
        float* dl_qkvw = grads.qkvw + l * 3 * C * C;
        float* dl_qkvb = grads.qkvb + l * 3 * C;
        float* dl_attprojw = grads.attprojw + l * C * C;
        float* dl_attprojb = grads.attprojb + l * C;
        float* dl_ln2w = grads.ln2w + l * C;
        float* dl_ln2b = grads.ln2b + l * C;
        float* dl_fcw = grads.fcw + l * 4 * C * C;
        float* dl_fcb = grads.fcb + l * 4 * C;
        float* dl_fcprojw = grads.fcprojw + l * C * 4 * C;
        float* dl_fcprojb = grads.fcprojb + l * C;
        float* l_ln1 = acts.ln1 + l * B * T * C;
        float* l_ln1_mean = acts.ln1_mean + l * B * T;
        float* l_ln1_rstd = acts.ln1_rstd + l * B * T;
        float* l_qkv = acts.qkv + l * B * T * 3 * C;
        float* l_atty = acts.atty + l * B * T * C;
        float* l_att = acts.att + l * B * NH * T * T;
        float* l_residual2 = acts.residual2 + l * B * T * C;
        float* l_ln2 = acts.ln2 + l * B * T * C;
        float* l_ln2_mean = acts.ln2_mean + l * B * T;
        float* l_ln2_rstd = acts.ln2_rstd + l * B * T;
        float* l_fch = acts.fch + l * B * T * 4 * C;
        float* l_fch_gelu = acts.fch_gelu + l * B * T * 4 * C;
        float* dl_ln1 = grads_acts.ln1 + l * B * T * C;
        float* dl_qkv = grads_acts.qkv + l * B * T * 3 * C;
        float* dl_atty = grads_acts.atty + l * B * T * C;
        float* dl_preatt = grads_acts.preatt + l * B * NH * T * T;
        float* dl_att = grads_acts.att + l * B * NH * T * T;
        float* dl_attproj = grads_acts.attproj + l * B * T * C;
        float* dl_residual2 = grads_acts.residual2 + l * B * T * C;
        float* dl_ln2 = grads_acts.ln2 + l * B * T * C;
        float* dl_fch = grads_acts.fch + l * B * T * 4 * C;
        float* dl_fch_gelu = grads_acts.fch_gelu + l * B * T * 4 * C;
        float* dl_fcproj = grads_acts.fcproj + l * B * T * C;
        float* dl_residual3 = grads_acts.residual3 + l * B * T * C;
        residual_backward(dl_residual2, dl_fcproj, dl_residual3, (int)(B * T * C));
        matmul_backward(dl_fch_gelu, dl_fcprojw, dl_fcprojb, dl_fcproj, l_fch_gelu, l_fcprojw,
                        (int)B, (int)T, (int)(4 * C), (int)C);
        gelu_backward(dl_fch, l_fch, dl_fch_gelu, (int)(B * T * 4 * C));
        matmul_backward(dl_ln2, dl_fcw, dl_fcb, dl_fch, l_ln2, l_fcw, (int)B, (int)T, (int)C,
                        (int)(4 * C));
        layernorm_backward(dl_residual2, dl_ln2w, dl_ln2b, dl_ln2, l_residual2, l_ln2w, l_ln2_mean,
                           l_ln2_rstd, (int)B, (int)T, (int)C);
        residual_backward(dresidual, dl_attproj, dl_residual2, (int)(B * T * C));
        matmul_backward(dl_atty, dl_attprojw, dl_attprojb, dl_attproj, l_atty, l_attprojw, (int)B,
                        (int)T, (int)C, (int)C);
        attention_backward(dl_qkv, dl_preatt, dl_att, dl_atty, l_qkv, l_att, (int)B, (int)T, (int)C,
                           (int)NH);
        matmul_backward(dl_ln1, dl_qkvw, dl_qkvb, dl_qkv, l_ln1, l_qkvw, (int)B, (int)T, (int)C,
                        (int)(3 * C));
        layernorm_backward(dresidual, dl_ln1w, dl_ln1b, dl_ln1, residual, l_ln1w, l_ln1_mean,
                           l_ln1_rstd, (int)B, (int)T, (int)C);
    }
    encoder_backward(grads.wte, grads.wpe, grads_acts.encoded, model->inputs, (int)B, (int)T,
                     (int)C);
}

void gpt_update(GPT* model, float learning_rate, float beta1, float beta2, float eps,
                float weight_decay, int t) {
    for (size_t i = 0; i < model->num_parameters; i++) {
        float param = model->params_memory[i];
        float grad = model->grads_memory[i];
        float m = beta1 * model->m_memory[i] + (1.0f - beta1) * grad;
        float v = beta2 * model->v_memory[i] + (1.0f - beta2) * grad * grad;
        float m_hat = m / (1.0f - powf(beta1, (float)t));
        float v_hat = v / (1.0f - powf(beta2, (float)t));
        model->m_memory[i] = m;
        model->v_memory[i] = v;
        model->params_memory[i] -=
            learning_rate * (m_hat / (sqrtf(v_hat) + eps) + weight_decay * param);
    }
}

void gpt_free(GPT* model) {
    free(model->params_memory);
    free(model->grads_memory);
    free(model->m_memory);
    free(model->v_memory);
    free(model->acts_memory);
    free(model->grads_acts_memory);
    free(model->inputs);
    free(model->targets);
    memset(model, 0, sizeof(*model));
}
