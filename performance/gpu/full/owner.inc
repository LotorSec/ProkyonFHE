// Optional reuse of host staging buffers. Every iteration encodes the source
// again and makes 16 independent public-key encryptions with stock SEAL.
struct ReusableActivationOwner {
    const D& source;
    double scale;
    CKKSEncoder& encoder;
    Encryptor& encryptor;
    Decryptor& decryptor;
    Segment* tx;
    Segment* rx;
    V* result;
    decltype(tile_ptr)& address;
    int threads;
    D columns[32]{};

    void prepare(V& fresh, bool copy=true) {
        check(source.size()==16*slots && fresh.size()==16);
        std::exception_ptr failure;
        const int nt=std::min(threads,16);
#pragma omp parallel for num_threads(nt) schedule(static)
        for(int k=0;k<16;++k) {
            try {
                auto pool=MemoryPoolHandle::ThreadLocal();
                auto& col=columns[k];
                col.resize(slots);
                const double* p=source.data()+4*slots*(k/4)+k%4;
                for(size_t i=0;i<slots;++i)col[i]=p[4*i];
                Plaintext plain(pool);
                encoder.encode(col,scale,plain,pool);
                auto& x=fresh[k];
                encryptor.encrypt(plain,x,pool);
                auto seg=tx[k%4];
                check(x.size()*x.coeff_modulus_size()*x.poly_modulus_degree()*sizeof(W)==seg.length/4);
                if(copy)memcpy(address(seg,k/4),x.data(),seg.length/4);
            } catch(...) {
#pragma omp critical(prokyon_owner_error)
                {if(!failure)failure=std::current_exception();}
            }
        }
        if(failure)std::rethrow_exception(failure);
    }
    // Call after the stream has finished writing the pinned receive pages.
    // Leave packed populated for replay and full coefficient comparisons.
    void finish(D& v,D& w,bool copy=true) {
        v.resize(16*slots);w.resize(16*slots);
        std::exception_ptr failure;
#pragma omp parallel for num_threads(threads) schedule(static)
        for(int j=0;j<32;++j) {
            try {
                // Split each thread's work between the two different sizes.
                int op=j%2,k=j/2;
                auto& x=result[op][k];
                auto seg=rx[4*op+k%4];
                if(copy)memcpy(x.data(),address(seg,k/4),seg.length/4);
                auto pool=MemoryPoolHandle::ThreadLocal();
                Plaintext plain(pool);
                decryptor.decrypt(x,plain);
                auto& col=columns[16*op+k];
                encoder.decode(plain,col,pool);
                check(col.size()==slots);
            } catch(...) {
#pragma omp critical(prokyon_owner_error)
                {if(!failure)failure=std::current_exception();}
            }
        }
        if(failure)std::rethrow_exception(failure);
        // Reassemble contiguous rows, avoiding four threads writing one line.
#pragma omp parallel for num_threads(threads) schedule(static)
        for(int chunk=0;chunk<64;++chunk){
            constexpr size_t span=slots/8;
            int op=chunk/32,tile=(chunk/8)%4;
            size_t a=(chunk%8)*span;
            const D* src=columns+16*op+4*tile;
            double* dst=(op?w:v).data()+4*slots*tile;
            for(size_t i=a;i<a+span;++i){
                dst[4*i]=src[0][i];dst[4*i+1]=src[1][i];
                dst[4*i+2]=src[2][i];dst[4*i+3]=src[3][i];
            }
        }
    }
};
const char* owner_arg=std::getenv("VR_OWNER_THREADS");
const int owner_threads=owner_arg?std::stoi(owner_arg):16;
check(owner_threads>0 && owner_threads<=32);
ReusableActivationOwner fast_owner{input,input_scale,codec,encrypt,decrypt,send,recv,packed,tile_ptr,owner_threads};
