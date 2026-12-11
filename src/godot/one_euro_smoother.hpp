#pragma once

#include "smoother.hpp"
#include "one_euro_filter.hpp"
#include <memory>

namespace godot
{

    class OneEuroFilterState : public RefCounted
    {
        GDCLASS(OneEuroFilterState, RefCounted);

    protected:
        static void _bind_methods();

    public:
        std::unique_ptr<OneEuroFilter> impl;

        OneEuroFilterState();
        virtual ~OneEuroFilterState();
    };

    class OneEuroSmoother : public Smoother
    {
        GDCLASS(OneEuroSmoother, Smoother);

    public:
        static constexpr double DEFAULT_MIN_CUTOFF = 0.1;
        static constexpr double DEFAULT_BETA = 0.005;
        static constexpr double DEFAULT_D_CUTOFF = 1.0;

    private:
        double min_cutoff = DEFAULT_MIN_CUTOFF;
        double beta = DEFAULT_BETA;
        double d_cutoff = DEFAULT_D_CUTOFF;

    protected:
        static void _bind_methods();

    public:
        OneEuroSmoother();
        virtual ~OneEuroSmoother();

        virtual Array _smoother_init() override;
        virtual Variant _smoother_next(Array state, double tstamp, Variant value) override;

        void set_min_cutoff(double val);
        double get_min_cutoff() const;

        void set_beta(double val);
        double get_beta() const;

        void set_d_cutoff(double val);
        double get_d_cutoff() const;
    };

} // namespace godot
