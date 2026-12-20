struct Input {
    const char* label;
    std::vector<double> values;
};

Input input_vector(uint32_t index, bool holdout) {
    std::vector<double> values(slots);
    if (!holdout) {
        for (size_t j = 0; j < slots; ++j)
            values[j] = 0.8 * std::cos(3.0 * (static_cast<double>(index) + j));
        return {"cosine", values};
    }
    if (index == 0) {
        for (size_t j = 0; j < slots; ++j)
            values[j] = j % 2 == 0 ? -0.8 : 0.8;
        return {"alternating", values};
    }
    if (index == 1) {
        for (size_t j = 0; j < slots; ++j)
            values[j] = (j % 2 == 0 ? 1.0 : -1.0) * (j + 1) / 32768.0;
        return {"small_signed", values};
    }
    if (index == 2) {
        std::fill(values.begin(), values.end(), 0.625);
        return {"constant", values};
    }
    if (index == 3)
        return {"zero", values};
    std::mt19937 generator(2261200u + index);
    for (auto& value : values)
        value = -0.8 + 1.6 * (static_cast<double>(generator()) / generator.max());
    return {"native_seeded_uniform", values};
}

