import numpy as np
from numpy.polynomial import Chebyshev as T, Polynomial as P
from scipy.optimize import least_squares,linprog,minimize
from itertools import permutations
lo,hi=-.375,.37501
def maxlogit(t):
    v=t+.625
    return np.where(v<=.75001,np.sqrt(3*v),(4-np.sqrt(np.maximum(3*v-2,0)))/3)
def approx():
    dom=[lo,hi]
    ref=T.interpolate(lambda t:1/np.sqrt(t+.625),12,domain=dom)
    z=np.cos(np.arange(2049)*np.pi/2048)
    x=lo+(z+1)*.5*(hi-lo)
    a=np.polynomial.chebyshev.chebvander(z,12)
    r=(1/np.sqrt(x+.625)-ref(x))*1e7
    w=maxlogit(x)
    a=a*w[:,None];r=r*w
    sol=linprog([0]*13+[1],np.block([[a,-np.ones((len(x),1))],[-a,-np.ones((len(x),1))]]),np.concatenate([r,-r]),bounds=[(None,None)]*14,method='highs',options={'threads':1})
    return T(ref.coef+sol.x[:13]/1e7,domain=dom).convert(kind=P)
p=approx()
print('lead',p.coef[-1],flush=True)
a=p.coef/p.coef[-1]
h=a[11]/6
def product(x):
    v=np.array([1.])
    for c,d,e in x.reshape(3,3):v=np.convolve(v,[e,d,c,2*h,1.])
    return v
def diff(x):return (a-product(x))[3:11]*100.
def jac(x):
    g=np.zeros((8,9))
    val=x.reshape(3,3)
    for i in range(3):
        f=[[e,d,c,2*h,1.] for c,d,e in val]
        t=np.convolve(f[i-1],f[i-2])
        for j in range(3):g[:8-j,3*i+j]=t[1+j:]
    return -g*100.
def coef(x):
    res=a-product(x)
    out=[h,p.coef[-1]]
    for c,d,e in x.reshape(3,3):
        c-=h*h;d-=c*h
        out.extend([c,d,e])
    out.extend([res[2],res[1]-h*res[2],res[0]])
    return out
grid=np.unique(np.r_[np.linspace(lo,hi,129),-.37499,.12501,.37501])
bound=maxlogit(grid)
real_error=1e6*bound*np.abs(p(grid)-1/np.sqrt(grid+.625))
print('ideal',real_error.max())
def risk(x):
    z=x.reshape(3,3)
    y=grid[:,None]
    f=y**4+2*h*y**3+y**2*z[:,0]+y*z[:,1]+z[:,2]
    deriv=f[:,[1,2,0]]*f[:,[2,0,1]]
    deriv[:,0]*=.5
    return bound*np.linalg.norm(deriv,axis=1)*p.coef[-1]
def obj(x):
    r=.12*risk(x)+real_error
    return np.linalg.norm(r,12)
def results(x):
    return np.round([obj(x),risk(x).max(),risk(x)[np.argmin(abs(grid-.125))],np.max(.12*risk(x)+real_error)],6)
best=1e4
rng=np.random.default_rng(44)
for i in range(28):
    init=rng.normal(0,0.3,9)
    y=least_squares(diff,init,jac=jac,max_nfev=150,gtol=1e-13,ftol=1e-13,xtol=1e-13)
    if abs(y.fun).max()>1e-9:continue
    for k in range(3):
        x=np.roll(y.x,k*3)
        if i==0: print('initial',results(x))
        res=minimize(obj,x,method='SLSQP',constraints={'type':'eq','fun':diff,'jac':jac},options={'ftol':1e-13,'maxiter':50})
        if abs(diff(res.x)).max()<1e-9 and res.fun<best:
            best=res.fun
            print(i,k,results(res.x),res.x,flush=True)
            np.savetxt('constants.txt',coef(res.x),fmt='%.17g')
