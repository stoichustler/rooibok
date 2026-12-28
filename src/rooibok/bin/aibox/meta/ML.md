# Machine Learning

Prev: [../README.md](../README.md). Next: [LLM.md](LLM.md). Hub: [../../../notes/rooibok.md](../../../notes/rooibok.md).

A learning reference for classical ML, from a hypothesis to a trained
model. Concepts follow the Stanford CS 229 VIP cheatsheets (Amidi &
Amidi). The last section maps those ideas onto the tiny decoder-only
model this tree actually runs (`llama2.md`).

Sources:

- https://github.com/afshinea/stanford-cs-229-machine-learning
- https://stanford.edu/~shervine/teaching/cs-229/

For more depth: CS 229 lecture notes at https://cs229.stanford.edu
and the CME 295 LLM notes in `LLM.md`.

How to read this:

| you want | start at |
|----------|----------|
| hypothesis, loss, train vs test | §1 |
| linear / logistic / GLM | §2 |
| SVM and kernels | §3 |
| GDA, Naive Bayes | §4 |
| trees, forests, boosting, k-NN | §5 |
| bias / variance / VC | §6 |
| k-means, hierarchical clustering | §7 |
| EM, GMM, PCA, ICA, density | §8 |
| neural nets, backprop | §9 |
| CNN and RNN | §10 |
| MDPs, Q-learning, policy gradient | §11 |
| metrics and cross-validation | §12 |
| diagnostics, regularization, practice | §13 |
| matrix / gradient / Newton's method | §14 |
| probability, Bayes, Gaussians | §15 |
| this repo's `llama` binary | §16 |

---

## 1. Supervised setup

You have labeled examples `(x, y)`. A **hypothesis** `h` maps an input
`x` to a prediction. Training picks parameters `theta` so `h` is useful
on new `x`, not only on the ones you already saw.

```
  x  ──►  h(theta, ·)  ──►  yhat

  yhat close to y   →  good on this example
  yhat far from y   →  pay a loss
```

| symbol | meaning |
|--------|---------|
| `m` | number of training examples |
| `n` | number of features per example |
| `x` | input, length `n` (often with a leading 1 for the bias) |
| `y` | label: a number, a class id, or `{0,1}` / `{-1,+1}` |
| `theta` | parameters the trainer is allowed to change |
| `h(theta, x)` | prediction for `x` |
| `L(yhat, y)` | loss on one example |
| `J(theta)` | cost: average (or sum) of losses on the training set |

```
empirical_risk(theta, data):
    s = 0
    for each (x, y) in data:
        s += L(h(theta, x), y)
    return s / len(data)
```

**True risk** is the same average over the unknown real distribution of
`(x, y)`. You cannot compute it. A held-out **test** set estimates the
risk of the **frozen** model, if those examples are iid from the same
distribution. Tune on validation, not on test.

```
  all labeled data
       │
       ├── train  →  fit theta
       ├── val    →  pick model / hyperparameters
       └── test   →  report the number once
```

| split | job |
|-------|-----|
| train | minimize `J` |
| validation | choose architecture, regularization, early stop |
| test | estimate risk of the frozen model; do not tune on it |

**Overfitting:** `J` on train is small, `J` on test is large. The model
memorized. **Underfitting:** both are large. The model is too simple, or
training did not finish.

The usual trainer is **gradient descent**. Walk downhill on `J`:

```
gradient_descent(theta, data, alpha, steps):
    for t in 1..steps:
        g = grad_J(theta, data)     # partial of J wrt each theta_j
        theta = theta - alpha * g
    return theta
```

`alpha` is the learning rate. Too big: diverge. Too small: crawl.

| flavor | how `g` is computed |
|--------|---------------------|
| batch | all `m` examples every step |
| stochastic (SGD) | one example |
| mini-batch | a small random subset |

---

## 2. Linear models

### 2.1 Linear regression

Predict a real number. Hypothesis is a dot product:

```
h(theta, x):
    return dot(theta, x)            # theta_0 + theta_1 x_1 + ...
```

Squared loss:

```
squared_error(theta, data):
    s = 0
    for each (x, y) in data:
        s += (h(theta, x) - y)^2
    return s / 2
```

Closed form (normal equation), when `X.T @ X` is invertible:

```
normal_equation(X, y):
    return inverse(X.T @ X) @ X.T @ y
```

`X` is the design matrix: one row per example. If `X.T @ X` is singular,
use the pseudoinverse or add L2 (§13).

LMS / Widrow–Hoff is SGD on this loss:

```
lms_update(theta, x, y, alpha):
    theta = theta + alpha * (y - h(theta, x)) * x
    return theta
```

### 2.2 Classification: three linear separators

Same `h(theta, x) = dot(theta, x)`, different ways of turning the score
into a class and a loss. Labels here are `y in {-1, +1}` unless noted.

```
  score = dot(theta, x)

      y * score
          │
   ────────┼────────►
     wrong │ correct
```

| model | predict | update idea |
|-------|---------|-------------|
| perceptron | `sign(score)` | add `y * x` when wrong |
| logistic | `sigmoid(score)` as `P(y=1)` | gradient of log loss |
| linear SVM | `sign(score)` | hinge: only care if `y*score < 1` |

```
perceptron_update(theta, x, y):
    if y * dot(theta, x) <= 0:
        theta = theta + y * x
    return theta
```

```
sigmoid(z):
    return 1 / (1 + exp(-z))        # in (0, 1)
```

Logistic regression (labels `y in {0,1}`):

```
logistic_predict(theta, x):
    return sigmoid(dot(theta, x))   # P(y = 1 | x)

log_loss(theta, data):
    s = 0
    for each (x, y) in data:
        p = logistic_predict(theta, x)
        s += -y * log(p) - (1-y) * log(1-p)
    return s
```

Softmax regression is the `K`-class cousin of logistic. This tree's
`llama` has a 512-way last layer; `sample()` applies softmax only when
`-t` is not 0 (`llama2.md` §5). Greedy (`-t 0`) is argmax on logits.

```
softmax(z):                         # z length K
    m = max(z)                      # for numeric stability
    for k in 1..K:
        p[k] = exp(z[k] - m)
    return p / sum(p)               # each p[k] in (0,1), sum 1
```

```
softmax_predict(W, x):
    return softmax(W @ x)           # P(y = k | x) for k = 1..K

cross_entropy(W, data):
    s = 0
    for each (x, y) in data:        # y is a class id
        p = softmax_predict(W, x)
        s += -log(p[y])
    return s
```

### 2.3 Generalized linear models (GLM)

Linear regression and logistic are two **GLMs**. Three pieces
(Ng / CS 229):

1. `y | x` comes from an **exponential-family** distribution with
   natural parameter `eta`.
2. The prediction we care about is `mu = E[y | x]`.
3. A linear score `eta = dot(theta, x)`.

The **link** `g` is `eta = g(mu)`. The table's last column is the
inverse link `mu = g^{-1}(eta)`. Those three assumptions use the
**canonical** link (`eta` is the exponential-family natural parameter).

```
exponential_family_log_prob(y, eta):
    # b(y) exp(eta * T(y) - a(eta))
    return log(b(y)) + eta * T(y) - a(eta)
```

| name | `y` | `mu = E[y]` | inverse link |
|------|-----|-------------|--------------|
| Gaussian (linreg) | real | `dot(theta, x)` | identity |
| Bernoulli (logistic) | `{0,1}` | `sigmoid(dot(theta, x))` | sigmoid |
| Poisson | count | `exp(dot(theta, x))` | exp |

Training a GLM is maximum likelihood: same as minimizing the negative
log likelihood of those `y` given `x`.

```
glm_nll(theta, data):
    s = 0
    for each (x, y) in data:
        eta = dot(theta, x)
        s += -exponential_family_log_prob(y, eta)
    return s
```

---

## 3. Support vector machines

Goal: a linear separator with the **largest margin**. Only points near
the boundary (the **support vectors**) matter.

```
  +  +  +
     +        │ margin │
              ├────────┤
  ────────────●────────●────────────  decision boundary
              ├────────┤
           −        │
        −  −  −
```

Hard-margin (data linearly separable, labels `±1`):

```
hard_margin_svm:
    find theta, b that minimize  0.5 * ||theta||^2
    subject to  y_i * (dot(theta, x_i) + b) >= 1   for every i
```

Soft-margin allows mistakes with slack `xi >= 0`. `C` trades margin
size against training error:

```
soft_margin_svm(C):
    minimize  0.5 * ||theta||^2  +  C * sum(xi)
    subject to  y_i * (dot(theta, x_i) + b) >= 1 - xi
                xi >= 0
```

| `C` | effect |
|-----|--------|
| large | few slacks, tight fit, overfit risk |
| small | more slacks, wider margin |

**Hinge** is the slack `xi` written as a loss. Soft-margin SVM is
hinge **plus** `0.5 * ||theta||^2` (the bias `b` is usually not
penalized):

```
hinge(theta, b, x, y):
    return max(0, 1 - y * (dot(theta, x) + b))

soft_margin_unconstrained(theta, b, data, C):
    return 0.5 * ||theta||^2 + C * sum over i of hinge(theta, b, x_i, y_i)
```

**Kernel trick.** If the data are not linearly separable in `x`, map to
a feature space `phi(x)` and never form `phi` explicitly. You only need
the kernel:

```
K(x, z):
    return dot(phi(x), phi(z))      # never build phi
```

```
kernel_svm_predict(alphas, b, data, x):
    s = b
    for each i with alpha[i] > 0:   # support vectors
        s += alpha[i] * y[i] * K(x[i], x)
    return sign(s)
```

```
linear_kernel(x, z):
    return dot(x, z)

polynomial_kernel(x, z, c, d):
    return (dot(x, z) + c)^d

rbf_kernel(x, z, gamma):
    return exp(-gamma * ||x - z||^2)
```

**SMO** (sequential minimal optimization) is the usual solver: update
two `alpha`s at a time so the constraints stay satisfied.

---

## 4. Generative learning

Discriminative models (`h: x → y`) learn `P(y | x)` or a score.
**Generative** models learn `P(x | y)` and `P(y)`, then use Bayes:

```
predict_class(x):
    for each class c:
        score[c] = log P(y = c) + log P(x | y = c)
    return argmax(score)
```

### 4.1 Gaussian discriminant analysis (GDA)

Assume `x | y = c` is Gaussian. CS 229 **GDA** shares one covariance
(linear boundary; also called LDA). **QDA** gives each class its own
covariance (quadratic boundary).

```
gda_fit(data):
    for each class c:
        phi[c]   = fraction of examples with y = c
        mu[c]    = mean of x among those examples
        Sigma[c] = covariance of x among those examples
        # LDA: one Sigma pooled over all classes
    return phi, mu, Sigma
```

```
gaussian_log_pdf(x, mu, Sigma):      # n = dim(x)
    r = x - mu
    return -0.5 * (n * log(2*pi) + log det(Sigma)
                   + dot(r, inverse(Sigma) @ r))
```

For GDA scoring, `n * log(2*pi)` is the same for every class and
cancels. LDA also cancels `log det(Sigma)` because `Sigma` is shared.

### 4.2 Naive Bayes

Features are assumed **independent given the class**. That is almost
never true, and the model is often still useful.

```
naive_bayes_predict(x):
    for each class c:
        s = log P(y = c)
        for each feature j:
            s += log P(x_j | y = c)    # the "naive" step
        score[c] = s
    return argmax(score)
```

| likelihood | typical `x` |
|------------|-------------|
| Bernoulli | binary bag-of-words |
| multinomial | word counts |
| Gaussian | real-valued features |

**Laplace smoothing** adds a fake count so unseen words do not zero out
the product:

```
smoothed_p(count_jc, count_c, V, alpha=1):
    return (count_jc + alpha) / (count_c + alpha * V)
```

---

## 5. Trees, ensembles, nearest neighbors

### 5.1 CART

A **decision tree** splits on one feature at a time. Leaves predict a
class (classification) or a mean (regression).

```
grow_tree(data, depth):
    if stopping_rule(data, depth):
        return Leaf(vote_or_mean(data))
    j, t = best_split(data)         # feature j, threshold t
    left  = rows with x_j < t
    right = rows with x_j >= t
    return Node(j, t, grow_tree(left), grow_tree(right))
```

`best_split` maximizes the drop in impurity (classification) or
minimizes variance (regression). **Information gain** is that drop
when impurity is entropy. CART often uses **Gini** instead.

```
entropy(p):                         # p[c] = class fractions
    s = 0
    for c with p[c] > 0:
        s += -p[c] * log2(p[c])
    return s

gini(p):
    return 1 - sum(p[c]^2)

info_gain(parent, left, right):
    return impurity(parent)
         - w_left  * impurity(left)
         - w_right * impurity(right)
```

Trees overfit if grown deep. Prune, cap depth, or ensemble them.

### 5.2 Bagging and random forests

**Bagging:** train many models on bootstrap samples, average them.

```
bagging_fit(data, B):
    models = []
    for b in 1..B:
        sample = resample_with_replacement(data)
        models.append(fit_tree(sample))
    return models

bagging_predict(models, x):
    return vote_or_mean([m.predict(x) for m in models])
```

A **random forest** is bagged trees that also try a random subset of
features at each split. That decorrelates the trees.

### 5.3 Boosting

Train models **in sequence**. Each new one focuses on examples the
current ensemble gets wrong.

**AdaBoost** (binary, `y in {-1,+1}`):

```
adaboost(data, T):
    w[i] = 1/m                      # uniform weights
    for t in 1..T:
        h[t] = weak_learner(data, weights=w)
        err  = weighted_error(h[t], data, w)
        a[t] = 0.5 * log((1 - err) / err)
        for each i:
            w[i] *= exp(-a[t] * y[i] * h[t](x[i]))
        w = w / sum(w)
    return H                     # H(x) = sign(sum_t a[t] * h[t](x))

adaboost_predict(H, x):
    s = 0
    for t in 1..T:
        s += a[t] * h[t](x)
    return sign(s)
```

**Gradient boosting** fits the next tree to the **residual** (negative
gradient of the loss). XGBoost / LightGBM are this with extra
regularization and clever splits.

```
gradient_boost(data, T, alpha):
    F = 0                           # running prediction
    for t in 1..T:
        r[i] = -dL/dF  at current F(x[i])     # residual
        h[t] = fit_tree(x, r)
        F = F + alpha * h[t]
    return F
```

| | bagging | boosting |
|--|---------|----------|
| order | parallel | sequential |
| typical effect | average cuts variance | sequence cuts bias |
| risk | underfit if trees are stumps | overfit if `T` is huge (variance too) |

### 5.4 k-nearest neighbors

No training beyond storing the data. Predict from the `k` closest
training points.

```
knn_predict(data, x, k):
    neighbors = k points in data with smallest dist(x, x_i)
    return vote_or_mean(neighbors)
```

**Kernel regression** is a soft version: every point votes, nearby
ones more.

```
kernel_regression(data, x, K, h):
    num = 0
    den = 0
    for each (x_i, y_i) in data:
        w = K(dist(x, x_i) / h)
        num += w * y_i
        den += w
    return num / den
```

---

## 6. Learning theory

Why should a small `J` on the training set say anything about new data?

**Hoeffding** (coin-flip bound). Draw `m` iid samples of a variable in
**`[0, 1]`** (0-1 loss). The sample mean `hat{phi}` is close to the
true mean `phi` with high probability:

```
hoeffding_ok(m, gamma):
    # P(|hat_phi - phi| > gamma)  <=  2 exp(-2 gamma^2 m)   # X in [0, 1]
    # for X in [a, b]:  2 exp(-2 m gamma^2 / (b-a)^2)
    return 2 * exp(-2 * gamma^2 * m)
```

More samples, or a looser `gamma`, make the bound smaller.

**PAC** ("probably approximately correct"), finite hypothesis class
`H`, 0-1 loss. You pick by **empirical risk minimization** (smallest
train error). With probability at least `1 - delta`, that pick's true
risk is within `2 gamma` of the **best hypothesis in H**:

```
samples_needed_agnostic(H, gamma, delta):
    # CS 229: m = O( (1/gamma^2) * log(|H| / delta) )
    return O( (1 / gamma^2) * (log |H| + log(1 / delta)) )
```

If some `h` in `H` has zero true risk (**realizable**), the same
style of bound is `O((1/epsilon) log(|H|/delta))` to get true risk
`<= epsilon` — linear in `1/epsilon`, not `1/epsilon^2`.

Infinite `H` (e.g. linear separators in `R^n`) uses **VC dimension**:
the size of the largest point set `H` can **shatter** (realize every
labeling).

```
  VC(linear classifiers in R^n) = n + 1
  VC(axis-aligned rectangles in R^2) = 4
```

Rule of thumb: you want `m` well above the VC dimension.

**Bias–variance** (squared loss, one test `x`):

```
error_decomposition:
    E[(yhat - y)^2]
        = bias^2        # (E[yhat] - true)^2     underfitting
        + variance      # E[(yhat - E[yhat])^2]  overfitting
        + noise         # you cannot beat this
```

| symptom | bias | variance | typical fix |
|---------|------|----------|-------------|
| train and test both bad | high | low | bigger model, more features, less regularization |
| train great, test bad | low | high | more data, simpler model, more regularization |

---

## 7. Clustering

No labels. Group points that are close.

### 7.1 k-means

```
kmeans(data, k):
    place k centroids  mu[1..k]     # random points, or k-means++
    repeat:
        for each x:
            c[x] = nearest centroid
        for each cluster j:
            pts = points with c[x] = j
            if pts is empty: re-seed mu[j]     # mean of 0 points is undefined
            else: mu[j] = mean(pts)
    until assignments stop changing
    return c, mu
```

Cost is within-cluster sum of squares:

```
kmeans_cost(data, c, mu):
    s = 0
    for each x:
        s += ||x - mu[c[x]]||^2
    return s
```

Local minima are common. Run several random inits, keep the lowest
cost. **k-means++** spreads the initial centroids.

`k` is a hyperparameter. Try several and look at the cost curve
("elbow") or a silhouette score.

### 7.2 Hierarchical clustering

Build a tree of clusters (**dendrogram**), not a flat `k`.

**Agglomerative** (bottom-up):

```
agglomerative(data, linkage):
    C = { {x} for each x }          # each point its own cluster
    while |C| > 1:
        A, B = pair in C with smallest linkage(A, B)
        merge A and B
    return the merge tree
```

| linkage | distance between clusters `A`, `B` |
|---------|--------------------------------------|
| single | min pairwise distance (chains, can trail) |
| complete | max pairwise distance (compact, can break) |
| average | mean pairwise distance |
| Ward | extra k-means cost of the merge |

Cut the dendrogram at a height to get `k` clusters.

---

## 8. EM, PCA, ICA, density

### 8.1 Expectation–Maximization

For models with **latent** variables `z` you never observe (mixture
membership, HMM state, …).

```
em(data, init_theta):
    theta = init_theta
    repeat:
        # E-step: posterior over latents given current theta
        for each example i:
            q[i] = P(z | x[i], theta)
        # M-step: maximize expected complete log-likelihood
        theta = argmax_theta  sum_i E_{q[i]}[ log P(x[i], z | theta) ]
    until theta stops moving
    return theta
```

Each step does not decrease the observed-data likelihood. It can still
land in a local max.

### 8.2 Gaussian mixture models

A GMM is a weighted sum of Gaussians. Latent `z` is "which component
generated this point".

```
gmm_e_step(x, pi, mu, Sigma):
    for k in 1..K:
        r[k] = pi[k] * gaussian_pdf(x, mu[k], Sigma[k])
    return r / sum(r)               # responsibilities

gmm_m_step(data, r):
    for k in 1..K:
        Nk     = sum over i of r[i, k]
        pi[k]  = Nk / m
        mu[k]  = sum_i r[i,k] * x[i]  / Nk
        Sigma[k] = sum_i r[i,k] * (x[i]-mu[k])(x[i]-mu[k]).T  / Nk
    return pi, mu, Sigma
```

k-means is the hard-assignment, equal isotropic-covariance cousin of
this (same `Sigma` for every component, proportional to `I`).

### 8.3 PCA

Find orthogonal directions of **most variance**. Used to compress,
denoise, and plot.

```
pca(X, k):
    center each column of X
    C = covariance(X)               # MLE: (1/m) X.T @ X, not 1/(m-1)
    eigvecs = top_k eigenvectors of C   # largest eigenvalues
    return X @ eigvecs              # n-D → k-D
```

Equivalently: SVD of the centered matrix. The first `k` right singular
vectors are the principal axes.

**Whitening** goes further: rotate onto those axes and scale each
coordinate to unit variance. Useful before ICA.

### 8.4 ICA

PCA finds uncorrelated axes. **ICA** wants **independent** sources
(blind source separation: mixed voices, mixed signals).

Model: observed `x = A @ s`, with source coordinates `s_j` independent
and non-Gaussian.

```
ica(X):
    X = whiten(X)
    find W such that s = W @ x has independent coordinates
    # typical: maximize non-Gaussianity (negentropy) of each s_j
    return W, s
```

Gaussian sources are not identifiable up to rotation, which is why
whitening + non-Gaussianity is the usual recipe (FastICA).

### 8.5 Density estimation

**Parametric.** Assume a family, fit by maximum likelihood or MAP.

```
mle(data, family):
    return argmax_theta  sum_i log P(x[i] | theta)

map(data, family, prior):
    return argmax_theta  sum_i log P(x[i] | theta) + log P(theta)
```

MLE on a Gaussian is sample mean and **MLE** covariance (`1/m`, not
the unbiased `1/(m-1)` in §15.3). MAP with a **Gaussian prior on
`theta` and squared loss** (Gaussian likelihood) is ridge (§13). That
is not MAP in general.

**Non-parametric.** Kernel (Parzen) density: put a bump on every point.

```
kde(data, x, K, h):
    s = 0
    for each x_i in data:
        s += K((x - x_i) / h)
    return s / (m * h^d)
```

Small `h`: spiky, overfit. Large `h`: smooth, underfit.

---

## 9. Neural networks

A **layer** is a linear map plus a pointwise nonlinearity. Stack them.

```
  x  ──►  z1 = W1 x + b1  ──►  a1 = f(z1)
     ──►  z2 = W2 a1 + b2 ──►  a2 = f(z2)
     ──►  ...
     ──►  yhat
```

```
dense(x, W, b, f):
    return f(W @ x + b)
```

### 9.1 Activations

| `f` | `f(z)` | note |
|-----|--------|------|
| sigmoid | `1 / (1 + exp(-z))` | saturates; old default |
| tanh | `2*sigmoid(2z) - 1` | zero-centered |
| ReLU | `max(0, z)` | default in conv nets |
| Leaky ReLU | `z` if `z>0` else `a*z` | avoids dead ReLUs |
| SiLU / swish | `z * sigmoid(z)` | gate in this tree's SwiGLU FFN |
| softmax | see §2.2 | last layer of a classifier |

```
relu(z):
    return max(0, z)

silu(z):
    return z * sigmoid(z)
```

### 9.2 Losses

| task | last layer | loss |
|------|------------|------|
| regression | linear | squared error |
| binary class | sigmoid | log loss |
| K-way class | softmax | cross-entropy |
| autoencoder | linear / sigmoid | reconstruction error |

```
cross_entropy_one(p, y):            # p = softmax(z), y class id
    return -log(p[y])
```

### 9.3 Backpropagation

Forward pass caches each `z` and `a`. Backward pass applies the chain
rule, layer by layer, from the loss back to the first `W`.

```
forward(x, weights):
    a[0] = x
    for L in 1..n_layers:
        z[L] = W[L] @ a[L-1] + b[L]
        a[L] = f(z[L])
    return a, z

backward(a, z, y, weights):
    g = dL_da[n_layers]             # from the loss
    for L in n_layers .. 1:
        g = g * f'(z[L])            # dL/dz; needs elementwise f
        dW[L] = outer(g, a[L-1])
        db[L] = g
        g = W[L].T @ g              # dL/da[L-1]
    return dW, db
```

`g * f'(z)` is for a **pointwise** `f` (ReLU, SiLU, sigmoid). Softmax
plus cross-entropy is not pointwise; at that last layer
`dL/dz = p - onehot(y)`.

Then SGD / Adam on `W, b`. Dropout and data scaling are in §13.
Residual connections are in `llama2.md` / §16, not in this skeleton.

This tree's `llama` **does not train**. It only runs the forward pass
of a net that was trained elsewhere (`llama2.md`).

### 9.4 Optimizers (training-time)

```
sgd(W, g, alpha):
    W = W - alpha * g

momentum(W, v, g, alpha, mu):
    v = mu * v + g
    W = W - alpha * v

adam(W, m, v, g, t, alpha, b1, b2, eps):
    m = b1 * m + (1-b1) * g
    v = b2 * v + (1-b2) * g*g
    mhat = m / (1 - b1^t)
    vhat = v / (1 - b2^t)
    W = W - alpha * mhat / (sqrt(vhat) + eps)
```

**Newton** uses the Hessian (second derivatives). Fast near a minimum,
expensive, and not the usual NN trainer:

```
newton_step(theta):
    return theta - inverse(H(theta)) @ grad_J(theta)
```

---

## 10. CNN and RNN

### 10.1 Convolutional nets

For grids (images, spectrograms). A **filter** slides, reusing the same
weights at every location.

```
conv2d(input, kernel):
    for each position (i, j):
        patch = input around (i, j), same shape as kernel
        out[i, j] = dot(patch, kernel)
    return out
```

```
  input image          filter           feature map
  ┌──────────┐         ┌───┐            ┌────────┐
  │ ██ ░░ ██ │   *     │ . │     =      │  ▓▓    │
  │ ░░ ██ ░░ │         │ . │            │    ▓▓  │
  └──────────┘         └───┘            └────────┘
```

| idea | job |
|------|-----|
| many filters | each looks for a different pattern |
| stride | how far the filter jumps |
| padding | keep spatial size, or not |
| pooling | downsample; max-pool is the common one |
| stack | early layers = edges; later = parts / objects |

```
max_pool(x, size=2, stride=2):
    for each non-overlapping window:
        out = max(window)
    return out
```

A typical image classifier: `conv → relu → pool` repeated, then dense
+ softmax.

### 10.2 Recurrent nets

For sequences. Hidden state `h_t` is a summary of `x_1 .. x_t`.

```
rnn_step(x_t, h_prev, Wx, Wh, b):
    h = tanh(Wx @ x_t + Wh @ h_prev + b)
    return h
```

```
  x1     x2     x3
  │      │      │
  v      v      v
  h1 ─► h2 ─► h3 ─► ...
```

Vanilla RNNs forget long context (**vanishing gradient**). **LSTM**
adds gates and a cell `c_t` that can carry information across many
steps:

```
lstm_step(x_t, h_prev, c_prev):
    i = sigmoid(Wi @ [h_prev, x_t])     # input gate
    f = sigmoid(Wf @ [h_prev, x_t])     # forget
    o = sigmoid(Wo @ [h_prev, x_t])     # output
    g = tanh   (Wg @ [h_prev, x_t])     # candidate
    c = f * c_prev + i * g
    h = o * tanh(c)
    return h, c
```

**GRU** is a smaller cousin (reset + update gates, no separate cell).

Transformers (`LLM.md` §2) largely replaced RNNs for language: attention
looks at the whole context at once instead of folding it into `h_t`.
This tree is a Transformer, not an LSTM (`llama2.md` §3).

---

## 11. Reinforcement learning

An **agent** takes actions in an environment, gets rewards, and wants
a lot of discounted reward over time.

```
  state s  ──►  agent policy  ──►  action a
       ▲                              │
       └──── reward r, next s' ◄──────┘
```

**Markov Decision Process:** `(S, A, P, R, gamma)`. Next state depends
only on current `s` and `a` (Markov). `gamma in [0, 1]` discounts the
future (`gamma = 1` only if episodes end).

```
return_from(t):
    G = 0
    discount = 1
    for k in t, t+1, ...:
        G += discount * r[k]
        discount *= gamma
    return G
```

### 11.1 Value functions

```
V_pi(s):
    return E[return from s, following policy pi]

Q_pi(s, a):
    return E[return from s after action a, then pi]
```

**Bellman** (backup). Policy evaluation vs optimality are different:

```
bellman_V_pi(V, s, pi):             # evaluation
    return E[ r + gamma * V(s') | s, a ~ pi ]

bellman_Q_pi(Q, s, a, pi):          # evaluation
    return E[ r + gamma * Q(s', a') | a' ~ pi ]

bellman_Q_star(Q, s, a):            # optimality (value / Q-learning)
    return E[ r + gamma * max_a' Q(s', a') ]
```

On a **terminal** `s'`, the backup is just `r` (no `gamma * max Q`).

**Value iteration:**

```
value_iteration(P, R, gamma):
    V = 0 for every s
    repeat:
        for each s:
            V[s] = max over a of  E[ r + gamma * V[s'] | s, a ]
    until V stops moving
    pi[s] = greedy action under V
    return pi, V
```

**Policy iteration:** evaluate `V_pi`, then make `pi` greedy on it, repeat.

### 11.2 Q-learning

Model-free. Learn `Q` from samples `(s, a, r, s')`. No `P` needed.

```
q_learning_step(Q, s, a, r, s', alpha):
    if s' is terminal:
        target = r
    else:
        target = r + gamma * max_a' Q[s', a']
    Q[s, a] = Q[s, a] + alpha * (target - Q[s, a])
```

**Deep Q-network (DQN):** `Q` is a neural net. Replay buffer and a
frozen target net keep the bootstrap target from chasing itself.

### 11.3 Policy gradient

Learn `pi_theta(a | s)` directly. REINFORCE:

```
reinforce(episodes, alpha):
    for each episode:
        for each step t:
            G = return_from(t)
            theta += alpha * G * grad_log_pi(a_t | s_t)
```

Subtracting a baseline `b(s)` (often `V(s)`) cuts variance:
`G - b(s)`. **Advantage** `A = Q - V` is the actor-critic version of
the same idea (replace `G` with `Q`). PPO / GRPO in `LLM.md` §5 are
policy gradients on language-model tokens.

---

## 12. Metrics and model selection

### 12.1 Classification

Predicted class vs true class. For binary:

```
            predicted +     predicted −
  true +      TP              FN
  true −      FP              TN
```

```
accuracy(TP, TN, n):
    return (TP + TN) / n

precision(TP, FP):                  # of predicted +, how many true
    return TP / (TP + FP)

recall(TP, FN):                     # of true +, how many caught
    return TP / (TP + FN)

F1(precision, recall):
    return harmonic_mean(precision, recall)

TPR(TP, FN):
    return recall(TP, FN)

FPR(FP, TN):
    return FP / (FP + TN)
```

**ROC** plots TPR against FPR as you slide the score threshold. **AUC**
is the area under that curve (1 = perfect, 0.5 = random).

**Log loss** is the metric twin of logistic / softmax training.

Confusion matrix for `K` classes: count `true i, predicted j` for every
pair. Accuracy is the diagonal sum over `n`.

### 12.2 Regression

```
mae(yhat, y):
    return mean(|yhat - y|)

mse(yhat, y):
    return mean((yhat - y)^2)

rmse(yhat, y):
    return sqrt(mse(yhat, y))

R2(yhat, y):                        # 1 = perfect; 0 = predict the mean
    return 1 - mse(yhat, y) / variance(y)   # can be negative
```

### 12.3 Ranking / retrieval

```
precision_at_k(ranked, relevant):
    return |top_k(ranked) ∩ relevant| / k

recall_at_k(ranked, relevant):
    return |top_k(ranked) ∩ relevant| / |relevant|
```

MAP and NDCG weight earlier ranks more. RAG in `LLM.md` §7 uses this
kind of retrieval metric.

### 12.4 Cross-validation

K-fold: split into `K` folds, train on `K-1`, validate on the held fold,
rotate.

```
kfold(data, K, train_fn, metric):
    scores = []
    folds = split(data, K)
    for i in 1..K:
        model = train_fn(all folds except i)
        scores.append(metric(model, folds[i]))
    return mean(scores), std(scores)
```

Leave-one-out is `K = m`. Expensive, low bias.

Use CV on **train+val**. The test set still sits untouched until the
end.

---

## 13. Diagnostics, regularization, practice

### 13.1 What is wrong

| train error | val error | likely |
|-------------|-----------|--------|
| high | high | underfit: more capacity, better features, longer training |
| low | high | overfit: more data, less capacity, more regularization |
| high | low | leak or a tiny val set; do not trust it |

**Learning curve:** plot train and val error against `m`. If they have
converged together at a high error, more data will not help. If there
is a wide gap, more data or more regularization will.

**Error analysis:** look at actual mistakes, group them, measure how
much each group costs. Fix the expensive group first.

**Ablative analysis:** remove one feature / module at a time and see
which one carried the accuracy.

### 13.2 Regularization

```
ridge(theta, data, lambda):          # often skip j = 0 (intercept)
    return J(theta, data) + (lambda / 2) * sum(theta[j]^2)

lasso(theta, data, lambda):          # same: usually no intercept penalty
    return J(theta, data) + lambda * sum(|theta[j]|)
```

| | L2 (ridge) | L1 (lasso) |
|--|------------|------------|
| weights | small | many exact zeros |
| use | default stabilizer | feature selection |

**Early stopping:** watch val loss, keep the checkpoint before it
rises.

**Dropout** (NNs, training only):

```
dropout(a, p):                      # p = keep probability
    mask = bernoulli(p) for each unit
    return (a * mask) / p           # inverted dropout
```

At inference, leave dropout off. This tree's `llama` has no dropout
path.

### 13.3 Data

```
standardize(x, mean, std):
    return (x - mean) / std         # mean/std from TRAIN only

minmax(x, lo, hi):
    return (x - lo) / (hi - lo)
```

Impute missing values from train statistics. One-hot or embed
categoricals. Shuffle. For images: random crop / flip as augmentation.

Class imbalance: class weights, oversample the rare class, or change
the metric (F1 / PR-AUC, not accuracy).

### 13.4 Training large models

| knob | typical first try |
|------|-------------------|
| learning rate | 3e-4 for Adam; grid / log search |
| batch size | as big as memory; scale `alpha` if you scale batch |
| epochs | until val plateaus |
| init | small random; He for ReLU, Xavier for tanh |

Mini-batch parallelism: split the batch across workers, average
gradients. Model parallelism: split the layers / matmuls. `LLM.md` §6
is this story for LLMs.

### 13.5 Ensembling at test time

```
ensemble_predict(models, x):
    return vote_or_mean([m.predict(x) for m in models])
```

Independent models (different inits, different bags) help more than
near-copies.

---

## 14. Algebra and calculus used in ML

### 14.1 Shapes

| object | shape | in code |
|--------|-------|---------|
| vector `x` | `n` | 1-D array |
| matrix `A` | `m × n` | 2-D array, row-major in this tree |
| identity `I` | `n × n` | ones on the diagonal |
| `A.T` | `n × m` | `A[j, i] = A.T[i, j]` |

```
dot(x, y):
    s = 0
    for j in 1..n:
        s += x[j] * y[j]
    return s

matmul(A, B):                       # A is m×k, B is k×n
    for i in 1..m:
        for j in 1..n:
            C[i, j] = dot(row i of A, column j of B)
    return C
```

This tree's hot path is int8 `matmul` of a vector against a weight
matrix (`llama2.md` §4).

Useful identities, as procedures:

```
transpose_product(A, B):
    return (A @ B).T == B.T @ A.T

inverse_if_square_full_rank(A):
    return A @ inverse(A) == I

solve(A, b):                        # prefer this over forming inverse
    return x such that A @ x == b
```

**Norms:**

```
l2(x):
    return sqrt(dot(x, x))

l1(x):
    return sum(|x[j]|)

frobenius(A):
    return sqrt(sum of A[i, j]^2)
```

**Eigen:** `A @ v = lambda * v`. Symmetric `A` has real `lambda` and
orthogonal `v`. PCA (§8.3) is "eigenvectors of the covariance".

**SVD:** `A = U @ S @ V.T` with `S` diagonal, nonnegative. Best rank-`k`
approximation of `A` is the first `k` singular components (Eckart–Young).

### 14.2 Gradient and Hessian

```
grad_f(theta):                      # vector of partials
    for each j:
        g[j] = df / d theta_j
    return g

hessian_f(theta):                   # matrix of second partials
    H[j, k] = d^2 f / d theta_j d theta_k
    return H
```

Gradient points to steepest **ascent**. Descent walks `-grad`.

Chain rule for a scalar `f(u(theta))`:

```
chain(f, u, theta):
    return grad_u(f) @ jacobian_theta(u)
```

Backprop (§9.3) is the chain rule run backwards through a graph.

**Lagrangian** for `min f(theta)` subject to `g_i(theta) <= 0`:

```
L(theta, lambdas):
    return f(theta) + sum_i lambda_i * g_i(theta)
```

KKT: stationarity of `L`, primal feasibility, `lambda_i >= 0`,
complementary slackness `lambda_i * g_i = 0`. SVM (§3) is this problem
with `g_i = 1 - y_i score_i`.

---

## 15. Probability used in ML

### 15.1 Core rules

```
P_or(A, B):
    return P(A) + P(B) - P_and(A, B)

P_given(A, B):                      # if P(B) > 0
    return P_and(A, B) / P(B)

P_and(A, B):
    return P_given(A, B) * P(B)
```

**Bayes:**

```
bayes(A, B):
    return P(B | A) * P(A) / P(B)
```

`P(A)` prior, `P(B | A)` likelihood, `P(A | B)` posterior.
Naive Bayes (§4.2) and MAP (§8.5) are this.

**Independence:** `P(A and B) = P(A) P(B)`. Conditional independence
given `C`: `P(A and B | C) = P(A | C) P(B | C)`.

**Law of total probability:**

```
P(B):
    return sum_i P(B | A_i) * P(A_i)    # A_i partition
```

### 15.2 Random variables

| | discrete | continuous |
|--|----------|------------|
| spec | `P(X = x)` | density `p(x)` |
| chance of a set | sum | integral |
| mean | `sum x P(X=x)` | `integral x p(x)` |

```
expectation(g, X):
    return mean of g(X)

variance(X):
    return E[(X - E[X])^2]          # also E[X^2] - (E[X])^2
```

**Bernoulli(`p`):** `{0,1}`, mean `p`. **Binomial(`m`, `p`):** count of
successes. **Categorical:** one of `K` ids; softmax outputs this.
**Gaussian(`mu`, `sigma^2`):** bell curve, determined by mean and
variance.

```
gaussian_pdf(x, mu, sigma):
    z = (x - mu) / sigma
    return exp(-0.5 * z^2) / (sigma * sqrt(2*pi))
```

Multivariate Gaussian: mean vector `mu`, covariance `Sigma` (SPD).
Contours are ellipsoids. GDA and GMMs (§4.1, §8.2) use this.

Two jointly Gaussian vectors: conditionals and marginals are Gaussian.
The conditional mean is a linear function of the observed part (this is
the Kalman-filter update, and the Gaussian-process posterior).

### 15.3 Estimation and limits

```
sample_mean(xs):
    return sum(xs) / m

sample_var(xs):                     # unbiased
    mu = sample_mean(xs)
    return sum((x - mu)^2) / (m - 1)
```

**Law of large numbers:** `sample_mean → E[X]` as `m` grows.
**Central limit theorem:** `(sample_mean - E[X]) * sqrt(m)` looks
Gaussian for large `m`. That is why "mean ± 1.96 se" intervals appear.

**MLE / MAP** again: §8.5. For a Bernoulli, MLE `p` is the sample
fraction of ones. For a Gaussian, MLE `mu` is the sample mean.

---

## 16. This tree: TinyStories llama

CS 229 is mostly about **fitting** `theta`. This binary **loads** a
`theta` that was already fit, then runs the forward pass over and over
to sample tokens (`llama2.md`).

| CS 229 idea | where it sits here |
|-------------|--------------------|
| hypothesis `h(theta, x)` | `forward(token, cache)` → `logits[512]` |
| `x` | residual stream, length 64, plus KV cache of `0..pos` |
| `theta` | int8 weights in `stories260K.q80.bin` |
| softmax classifier (§2.2) | last matmul `Wcls`; softmax in `sample` if `-t != 0` |
| cross-entropy (§2.2, §9.2) | typical train-time loss; **not** in this binary |
| gradient descent / backprop | train-time; **not** in this binary |
| SiLU activation (§9.1) | SwiGLU FFN: `silu(W1 x) * W3 x` |
| residual net | `x += attn`; `x += ffn` |
| softmax as categorical (§15) | sampler draws the next token id |
| temperature | `logits /= T` then softmax (`-t`) |
| greedy vs sample | `-t 0` is next-token argmax; `-t > 0` samples |
| matmul (§14) | int8 grouped dot, `GS=4` |
| no dropout / no SGD | this binary is inference only |

```
  CS 229 training loop              this binary

  data (x, y)                       prompt text
       │                                 │
       v                                 v
  h(theta, x)  →  loss              encode → token ids
       │                                 │
       v                                 v
  grad → update theta               forward(token, cache) → logits
       │                                 │
       v                                 v
  repeat until J small              softmax / argmax → next token
                                         │
                                         v
                                    decode → print; repeat
```

The model is a 5-layer Transformer (attention + SwiGLU), not a
linear SVM and not an LSTM. Read `LLM.md` §2 for attention, then
`llama2.md` for the actual shapes (`dim=64`, vocab `512`).

What CS 229 still buys you when you read `llama.cc`:

1. **Softmax** is a GLM inverse link (§2.3) and a categorical
   distribution (§15). Numeric stability is `exp(z - max(z))`.
2. **Argmax vs sample** is the mode of `P(next token | context)` vs
   drawing from that categorical. Greedy next-token is **not** MAP
   over a whole string (that would need search).
3. **Int8 matmul** is the same `W @ x` as linear regression, with a
   scale per group of 4 weights.
4. **SiLU** is just another `f` in §9.1; gated with a second linear
   map it is SwiGLU.
5. This binary does not train. TinyStories 260K is a small net, so
   greedy `-t 0` is the least noisy setting (`llama2.md` §5). How it
   was trained (optimizer, dropout) is not in this tree.

---

EVERYDAY'S A HUSTLE.
