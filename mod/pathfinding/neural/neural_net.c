#include <string.h>

#include "neural.h"

// The weights file starts with `HEADER_WORD_COUNT` little-endian 32-bit words: the magic
// number, the format version, and the input, hidden, and output neuron counts.
#define WEIGHTS_MAGIC 0x4e4e4347u    // "GCNN" read as a little-endian 32-bit word
#define WEIGHTS_VERSION 1u
#define HEADER_WORD_COUNT 5

// Coefficients of the [7/6] Padé approximant of `tanh`, from Lambert's continued fraction:
// x * (A0 + A1 x^2 + A2 x^4 + x^6) / (A0 + B1 x^2 + B2 x^4 + B3 x^6).
#define TANH_A0 135135.0f
#define TANH_A1 17325.0f
#define TANH_A2 378.0f
#define TANH_B1 62370.0f
#define TANH_B2 3150.0f
#define TANH_B3 28.0f

// Weights file layout after the header, as `save_weights()` in neural_model.py writes it. Each
// matrix holds one row per neuron of its layer, with one weight per input of that layer. The
// fields are all floats, which leaves no padding in the struct; `fread()` reads it in one piece.
typedef struct {
    float hidden1_weights[NEURAL_HIDDEN_COUNT * NEURAL_INPUT_COUNT];
    float hidden1_biases[NEURAL_HIDDEN_COUNT];
    float hidden2_weights[NEURAL_HIDDEN_COUNT * NEURAL_HIDDEN_COUNT];
    float hidden2_biases[NEURAL_HIDDEN_COUNT];
    float output_weights[NEURAL_OUTPUT_COUNT * NEURAL_HIDDEN_COUNT];
    float output_biases[NEURAL_OUTPUT_COUNT];
    float log_noise_scales[NEURAL_OUTPUT_COUNT];    // log of the noise standard deviation
} NeuralWeights;

static NeuralWeights weights;
static bool is_loaded;

// Hidden-layer weights transposed to one row per input, with one weight per neuron. The
// weights of each input are then contiguous, which lets `run_hidden_layer()` skip zero inputs.
static float hidden1_by_input[NEURAL_INPUT_COUNT * NEURAL_HIDDEN_COUNT];
static float hidden2_by_input[NEURAL_HIDDEN_COUNT * NEURAL_HIDDEN_COUNT];


// `transpose_weights` writes the transpose of `matrix`, which is stored row by row with
// `row_count` rows of `column_count` values, into `transposed`.
static void transpose_weights(const float *matrix, int row_count, int column_count,
                              float *transposed) {
    for (int row_index = 0; row_index < row_count; row_index++) {
        for (int column_index = 0; column_index < column_count; column_index++) {
            float value = matrix[row_index * column_count + column_index];
            transposed[column_index * row_count + row_index] = value;
        }
    }
}


// `is_matching_header` tells whether the file `header` names this format version and the
// layer sizes that the mod was built with.
static bool is_matching_header(const unsigned *header) {
    bool is_known_format = header[0] == WEIGHTS_MAGIC && header[1] == WEIGHTS_VERSION;
    bool are_layers_matching = header[2] == NEURAL_INPUT_COUNT && header[3] == NEURAL_HIDDEN_COUNT;
    return is_known_format && are_layers_matching && header[4] == NEURAL_OUTPUT_COUNT;
}


// `load_neural_weights` reads the header and the weights, then builds the transposed
// hidden-layer weights. It marks the network unloaded first; otherwise, a failed read after an
// earlier load would leave partly overwritten weights in use.
bool load_neural_weights(const char *path) {
    is_loaded = false;
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    unsigned header[HEADER_WORD_COUNT];
    size_t header_count = fread(header, sizeof header[0], HEADER_WORD_COUNT, file);
    bool is_header_read = header_count == HEADER_WORD_COUNT;
    if (is_header_read && is_matching_header(header))
        is_loaded = fread(&weights, sizeof weights, 1, file) == 1;
    fclose(file);

    // Layout that `run_hidden_layer()` reads.
    if (is_loaded) {
        transpose_weights(weights.hidden1_weights, NEURAL_HIDDEN_COUNT, NEURAL_INPUT_COUNT,
                          hidden1_by_input);
        transpose_weights(weights.hidden2_weights, NEURAL_HIDDEN_COUNT, NEURAL_HIDDEN_COUNT,
                          hidden2_by_input);
    }
    return is_loaded;
}


// `is_neural_pathing_active` needs both the switch and loaded weights. Without weights, the
// hand-made pathfinding keeps driving.
bool is_neural_pathing_active(void) {
    return is_neural_pathing_on && is_loaded;
}


// `approximate_tanh` computes `tanh(x)` with a rational function. A decision takes 4 microseconds
// with it instead of 21 with `tanhf()`, and the network took about 90 % of a training run. With
// random weights, the network outputs differed from the exact `tanh` of PyTorch by 1.7e-9.
static float approximate_tanh(float x) {
    float x2 = x * x;                                                   // `x` squared
    float numerator = x * (TANH_A0 + x2 * (TANH_A1 + x2 * (TANH_A2 + x2)));
    float denominator = TANH_A0 + x2 * (TANH_B1 + x2 * (TANH_B2 + x2 * TANH_B3));

    // For large `|x|`, the ratio would exceed 1; the clamp keeps the result within -1..1.
    return clamp_float(numerator / denominator, -1, 1);
}


// `run_hidden_layer` computes one layer of `NEURAL_HIDDEN_COUNT` tanh neurons. It adds the
// weight row of each input to the neuron sums, which lets it skip inputs that are zero: absent
// neighbors and squads leave many inputs at zero.
static void run_hidden_layer(const float *weights_by_input, const float *biases,
                             const float *inputs, int input_count, float *outputs) {
    float sums[NEURAL_HIDDEN_COUNT];
    memcpy(sums, biases, sizeof sums);
    for (int input_index = 0; input_index < input_count; input_index++) {
        float x = inputs[input_index];                                  // input value
        if (x == 0)
            continue;
        const float *row = &weights_by_input[input_index * NEURAL_HIDDEN_COUNT];
        for (int neuron_index = 0; neuron_index < NEURAL_HIDDEN_COUNT; neuron_index++)
            sums[neuron_index] += row[neuron_index] * x;
    }
    for (int neuron_index = 0; neuron_index < NEURAL_HIDDEN_COUNT; neuron_index++)
        outputs[neuron_index] = approximate_tanh(sums[neuron_index]);
}


// `run_output_layer` computes the linear output neurons from the second hidden layer.
static void run_output_layer(const float *hidden, float *outputs) {
    for (int output_index = 0; output_index < NEURAL_OUTPUT_COUNT; output_index++) {
        const float *row = &weights.output_weights[output_index * NEURAL_HIDDEN_COUNT];
        float sum = weights.output_biases[output_index];
        for (int neuron_index = 0; neuron_index < NEURAL_HIDDEN_COUNT; neuron_index++)
            sum += row[neuron_index] * hidden[neuron_index];
        outputs[output_index] = sum;
    }
}


// `run_neural_net` chains the two hidden layers and the output layer, as `PolicyNet.forward()`
// does in training.
void run_neural_net(const float *inputs, float *outputs) {
    float hidden1[NEURAL_HIDDEN_COUNT];
    float hidden2[NEURAL_HIDDEN_COUNT];
    run_hidden_layer(hidden1_by_input, weights.hidden1_biases, inputs, NEURAL_INPUT_COUNT,
                     hidden1);
    run_hidden_layer(hidden2_by_input, weights.hidden2_biases, hidden1, NEURAL_HIDDEN_COUNT,
                     hidden2);
    run_output_layer(hidden2, outputs);
}


// `draw_uniform` returns a uniform random number strictly between 0 and 1. The half step keeps
// it above 0; otherwise, a draw of 0 would make `logf()` in `add_sampling_noise()` infinite.
static float draw_uniform(void) {
    return (next_random(&neural_random_state) + 0.5f) / RANDOM_RANGE;
}


// `add_sampling_noise` draws one standard normal value per output with the Box-Muller method,
// and scales it by the noise standard deviation of that output.
void add_sampling_noise(float *outputs) {
    for (int output_index = 0; output_index < NEURAL_OUTPUT_COUNT; output_index++) {
        float radius_uniform = draw_uniform();
        float angle_uniform = draw_uniform();
        float radius = sqrtf(-2 * logf(radius_uniform));
        float normal = radius * cosf(2 * PI * angle_uniform);
        float scale = expf(weights.log_noise_scales[output_index]);
        outputs[output_index] += scale * normal;
    }
}
