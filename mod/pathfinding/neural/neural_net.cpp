#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>

#include "neural.h"
#include "fast_math.h"
#include "hashing.h"
#include "rng.h"

using namespace std;

namespace {

constexpr uint32_t weightsMagic = 0x4e4e4347u;        // "GCNN" as a little-endian word
constexpr uint32_t weightsVersion = 1u;               // format version of the weights file
constexpr int headerWordCount = 5;        // magic, version, input, hidden, and output counts
constexpr int hiddenCount = 192;          // neurons in each of the two hidden layers
// [7/6] Padé approximant of `tanh`, from Lambert's continued fraction:
// x * (A0 + A1 x^2 + A2 x^4 + x^6) / (A0 + B1 x^2 + B2 x^4 + B3 x^6)
constexpr float tanhA0 = 135135.0f;
constexpr float tanhA1 = 17325.0f;
constexpr float tanhA2 = 378.0f;
constexpr float tanhB1 = 62370.0f;
constexpr float tanhB2 = 3150.0f;
constexpr float tanhB3 = 28.0f;

// Weights file after its header, from `save_weights()` in neural_model.py, one row per neuron.
struct NeuralWeights_ {
    float hidden1Weights[hiddenCount * neural::inputCount];
    float hidden1Biases[hiddenCount];
    float hidden2Weights[hiddenCount * hiddenCount];
    float hidden2Biases[hiddenCount];
    float outputWeights[neural::outputCount * hiddenCount];
    float outputBiases[neural::outputCount];
    float logNoiseScales[neural::outputCount];        // log of the noise standard deviation
};

// One read fills the struct from the file, which has no padding between the arrays.
static_assert(sizeof(NeuralWeights_) ==
              sizeof(float) * (hiddenCount * (neural::inputCount + hiddenCount + 2) +
                               neural::outputCount * (hiddenCount + 2)));

// Load state of the network, and its hidden-layer weights in the layout that the code reads.
struct LoadedNet_ {
    bool isLoaded = false;        // `Weights` holds the weights file
    // One row per input, with one weight per neuron, so that the row of a zero input is skipped.
    float hidden1WeightsByInput[neural::inputCount * hiddenCount] = {};
    float hidden2WeightsByInput[hiddenCount * hiddenCount] = {};
};

constinit NeuralWeights_ Weights = {};
constinit LoadedNet_ LoadedNet;


// `transposeWeights` writes the transpose of `matrix` into `transposedMatrix`. `matrix` is stored
// row by row with `rowCount` rows of `columnCount` values.
void transposeWeights(span<const float> matrix,
                      int rowCount,
                      int columnCount,
                      span<float> transposedMatrix) {

    for (int i = 0; i < rowCount; i++) {
        for (int j = 0; j < columnCount; j++) {
            int index = i * columnCount + j;
            int transposedIndex = j * rowCount + i;
            transposedMatrix[transposedIndex] = matrix[index];
        }
    }
}


// `isMatchingHeader` tells whether the file `header` holds the magic number, the format version,
// and the layer sizes that the mod was built with.
bool isMatchingHeader(span<const uint32_t, headerWordCount> header) {
    bool isKnownFormat = header[0] == weightsMagic && header[1] == weightsVersion;
    bool areLayersMatching = header[2] == neural::inputCount && header[3] == hiddenCount;
    bool isMatching = isKnownFormat && areLayersMatching && header[4] == neural::outputCount;
    return isMatching;
}


// `approximateTanh` computes `tanh(x)` with a rational function, 5 times faster than `tanhf()`:
// the network took 90 % of a training run. With random weights, it matched PyTorch to 1.7e-9.
float approximateTanh(float x) {
    float x2 = squared(x);
    float numerator = x * (tanhA0 + x2 * (tanhA1 + x2 * (tanhA2 + x2)));
    float denominator = tanhA0 + x2 * (tanhB1 + x2 * (tanhB2 + x2 * tanhB3));

    // For large `|x|`, the ratio leaves the range -1..1 of `tanh`.
    float limitedRatio = clampFloat(numerator / denominator, -1.0f, 1.0f);
    return limitedRatio;
}


// `runHiddenLayer` returns one layer of `hiddenCount` tanh neurons. It adds the weight row of
// each input, so that it skips the many zero inputs of absent neighbors and squads.
array<float, hiddenCount> runHiddenLayer(span<const float> weightsByInput,
                                         span<const float, hiddenCount> biases,
                                         span<const float> inputs) {

    array<float, hiddenCount> neuronValues;
    memcpy(neuronValues.data(), biases.data(), sizeof neuronValues);
    for (int i = 0; i < ssize(inputs); i++) {
        float x = inputs[i];
        if (x == 0.0f)
            continue;

        // This hot loop reads a row pointer and a copy of the input: neither can change in it.
        const float *row = &weightsByInput[i * hiddenCount];
        for (int j = 0; j < hiddenCount; j++) {
            neuronValues[j] += row[j] * x;
        }
    }
    for (float &neuronValue : neuronValues) {
        neuronValue = approximateTanh(neuronValue);
    }
    return neuronValues;
}


// `runOutputLayer` computes the linear output neurons from the values of the second hidden layer.
// `weights` holds one row per output neuron.
void runOutputLayer(span<const float> weights,
                    span<const float, neural::outputCount> biases,
                    span<const float, hiddenCount> hiddenValues,
                    span<float, neural::outputCount> outputs) {

    for (int i = 0; i < neural::outputCount; i++) {
        const float *row = &weights[i * hiddenCount];
        float sum = biases[i];
        for (int j = 0; j < hiddenCount; j++) {
            sum += row[j] * hiddenValues[j];
        }
        outputs[i] = sum;
    }
}

}        // --------------------- END namespace ---------------------


constinit uint32_t neural::RandomState = rng::start(hashing::mixBits(1));


// `neural::loadWeights` reads the header and weights, then transposes the hidden-layer weights.
// It marks the network unloaded first, so that a failed read leaves no partial weights in use.
bool neural::loadWeights(const char *filePath) {
    LoadedNet.isLoaded = false;
    unique_ptr<FILE, decltype(&fclose)> WeightsFile(fopen(filePath, "rb"), &fclose);
    if (!WeightsFile)
        return false;

    uint32_t header[headerWordCount];
    bool isHeaderRead = fread(header, sizeof header, 1, WeightsFile.get()) == 1;
    if (isHeaderRead && isMatchingHeader(header))
        LoadedNet.isLoaded = fread(&Weights, sizeof Weights, 1, WeightsFile.get()) == 1;

    // `runHiddenLayer()` reads one row per input, but the file holds one row per neuron.
    if (LoadedNet.isLoaded) {
        transposeWeights(Weights.hidden1Weights, hiddenCount, neural::inputCount,
                         LoadedNet.hidden1WeightsByInput);
        transposeWeights(Weights.hidden2Weights, hiddenCount, hiddenCount,
                         LoadedNet.hidden2WeightsByInput);
    }
    return LoadedNet.isLoaded;
}


// `neural::isPathingActive` returns true when the switch is on and the weights are loaded.
// Otherwise, the hand-made pathfinding drives the units.
bool neural::isPathingActive() {
    bool isActive = switches::IsNeuralPathingOn && LoadedNet.isLoaded;
    return isActive;
}


// `neural::runNetwork` runs the same layers as `PolicyNet.forward()` in training. With
// `isSampling`, it adds normal noise to each output, drawn with the Box-Muller method.
void neural::runNetwork(span<const float, neural::inputCount> inputs,
                        span<float, neural::outputCount> outputs,
                        bool isSampling) {

    array<float, hiddenCount> hidden1Values =
        runHiddenLayer(LoadedNet.hidden1WeightsByInput, Weights.hidden1Biases, inputs);
    array<float, hiddenCount> hidden2Values =
        runHiddenLayer(LoadedNet.hidden2WeightsByInput, Weights.hidden2Biases, hidden1Values);
    runOutputLayer(Weights.outputWeights, Weights.outputBiases, hidden2Values, outputs);
    if (!isSampling)
        return;

    for (int i = 0; i < neural::outputCount; i++) {
        // A draw can be 0 but not 1, and the logarithm of 0 would be infinite.
        float radiusUniform = 1.0f - rng::drawFraction(neural::RandomState);
        float angleUniform = rng::drawFraction(neural::RandomState);

        float radius = sqrt(-2.0f * log(radiusUniform));
        float normalDraw = radius * cos(2.0f * pi * angleUniform);
        float scale = exp(Weights.logNoiseScales[i]);
        outputs[i] += scale * normalDraw;
    }
}
