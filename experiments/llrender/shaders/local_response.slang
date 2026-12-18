// SPDX-License-Identifier: GPL-3.0-or-later
module local_response;

// Both response models consume the same direct and wrapped light.
// Call sites specialize by material type without preprocessor permutations.
public struct Lighting {
    public float3 direct;
    public float3 indirect;
    public float nl;
    public float nv;
    public float nh;
    public float vh;
    public bool projector;
};

public interface ISurface {
    float3 evaluate(Lighting light);
}

public float3 applyLight<T : ISurface>(T model, Lighting light) {
    return model.evaluate(light);
}

public float3 linearize(float3 c) {
    return select(c < 0.04045, c/12.92, pow((c+0.055)/1.055, 2.4));
}

float fifth(float x) { return x*x*x*x*x; }

float3 material(float3 base, float4 surface, float nl, float nv, float nh, float vh) {
    float rough = max(8.0/255.0,surface.g);
    float m = surface.b;
    float a = rough*rough;
    float a2 = a*a;
    float k = 1 + (a2-1)*nh*nh;
    float distribution = a2 / (k*k);
    float masking = 1 / ((nl+sqrt(a2+(1-a2)*nl*nl)) * (nv+sqrt(a2+(1-a2)*nv*nv)));
    float3 f = lerp(lerp(float3(0.04),base,m),float3(1),fifth(1-vh));
    float3 diffuse = (1-f) * (1-m) * 0.96 * base;
    float3 response = (diffuse + f * distribution * masking) * (nl / 3.14159265);
    return 3.25 * min(response, 10.0);
}


public struct Pbr : ISurface {
    public float3 base;
    public float4 surface;

    public float3 evaluate(Lighting l) {
        float3 response=material(base,surface,max(l.nl,0.001),max(abs(l.nv),0.001),l.nh,l.vh);
        return (l.direct+l.indirect)*response;
    }
};

public struct Legacy : ISurface {
    public float3 base;
    public float3 specular;
    public float lobe;

    public float3 evaluate(Lighting l) {
        float nl=max(l.nl,1e-6);
        float gain=(1+0.8*fifth(1-l.vh))*min(1,max(l.nv,1e-6)/nl)*saturate(6*nl)/max(l.vh,0.001);
        float3 reflected=l.direct*linearize(specular)*lobe*gain;
        if (l.projector) reflected=min(reflected,1.0);
        return (l.direct*nl+l.indirect*max(-l.nl,0))*linearize(base)+reflected;
    }
};
