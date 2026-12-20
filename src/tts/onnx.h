// Runs the app's small speech models (ONNX files: the two liltts voices and the Silero speech detector) on the
// processor, with no library behind it. Only the operations those files use are here.
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace nn {

enum { kFloat = 1, kInt = 7, kBool = 9 };       // the ONNX numbers of these types; int32 and the rest are read as int64

struct Tensor {
    int type = 0;                               // 0: not there
    std::vector<int64_t> dims;
    std::shared_ptr<std::vector<float>> f;
    std::shared_ptr<std::vector<int64_t>> i;    // whole numbers and truth values

    size_t size() const { size_t n = 1; for (int64_t d : dims) n *= (size_t)d; return type ? n : 0; }
    float* fp() const { return f->data(); }
    int64_t* ip() const { return i->data(); }

    static Tensor floats(std::vector<int64_t> dims);
    static Tensor ints(std::vector<int64_t> dims, int type = kInt);
    static Tensor row(const std::vector<int64_t>& values);      // {1, n}
    static Tensor scalar(int64_t value);                        // {}
    static Tensor one(int64_t value);                           // {1}
    static Tensor oneFloat(float value);                        // {1}
};

struct Graph;

class Model {
public:
    Model();
    ~Model();
    bool load(const std::string& path, std::string& err);
    // inputs by the names the model gives them; false with the reason when something in it cannot be run
    bool run(const std::map<std::string, Tensor>& inputs, std::map<std::string, Tensor>& outputs, std::string& err) const;

private:
    std::unique_ptr<Graph> graph_;
    std::vector<std::pair<int, Tensor>> fixed_;     // the weights, by value number
    int values_ = 0;
};

}  // namespace nn
