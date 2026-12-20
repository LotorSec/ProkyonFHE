// Depth-one jobs borrow the caller's callback. The owner joins both columns
// even on failure before releasing any input, callback or owner references.
// No spinning in the producer sharing a CPU with the separate worker.
class alignas(64) ColumnLane {
    mutex lock;
    condition_variable ready, done;
    atomic<bool> busy{false};
    bool stopping = false;
    void *argument = nullptr;
    void (*invoke)(void *) = nullptr;
    exception_ptr failure;
    thread producer;
    void loop(int cpu) {
        pin_lane(cpu);
        unique_lock<mutex> held(lock);
        for (;;) {
            ready.wait(held, [this] {return stopping || busy.load(memory_order_relaxed);});
            if (stopping) return;
            held.unlock();
            try {invoke(argument);}
            catch (...) {failure=current_exception();}
            held.lock();
            argument = nullptr;
            invoke = nullptr;
            busy.store(false,memory_order_release);
            done.notify_one();
        }
    }
public:
    explicit ColumnLane(int cpu): producer([this,cpu]{loop(cpu);}) {}
    template<class F> void start(F &job) {
        {
            lock_guard<mutex> held(lock);
            need(!busy.load(memory_order_relaxed) && !stopping);
            failure = nullptr;
            argument = &job;
            invoke = [](void *p){(*static_cast<F*>(p))();};
            busy.store(true,memory_order_relaxed);
        }
        ready.notify_one();
    }
    exception_ptr finish() {
        for (unsigned i=0; i<512; ++i) {
            if (!busy.load(memory_order_acquire)) return failure;
            _mm_pause();
        }
        unique_lock<mutex> held(lock);
        done.wait(held,[this]{return !busy.load(memory_order_acquire);});
        return failure;
    }
    ~ColumnLane() {
        {
            lock_guard<mutex> held(lock);
            stopping=true;
        }
        ready.notify_one();
        producer.join();
    }
};
