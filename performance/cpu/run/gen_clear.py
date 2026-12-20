"""Add only a post-warmup barrier and first/last markers to the original clear harness."""
from pathlib import Path
s=Path('clear_shm.cpp').read_text()
a='    const auto start = now();'
b='    if (i >= 4) {'
assert s.count(a)==1 and s.count(b)==1
s=s.replace(a,'''    if (i==4) {
      std::cerr << "ready" << std::endl;
      char go;
      get(STDIN_FILENO,&go,1);
      require(go=='G',"barrier failed");
    }
'''+a)
s=s.replace(b,b+'''
      if (i==4) std::cerr << "first_ns=" << start << std::endl;
      if (i==n+3) std::cerr << "last_ns=" << opened << std::endl;''')
Path('bin/clear_timed.cpp').write_text(s)
