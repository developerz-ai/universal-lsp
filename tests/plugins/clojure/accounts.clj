(ns shop.accounts
  "Looks up and greets accounts."
  (:require [clojure.string :as str]
            [shop.repo :as repo]
            [clojure.test :refer [deftest is testing]]))

(def default-region "eu")

(defonce directory (atom {}))

(defrecord Account [id name])

(defprotocol Describable
  (describe [this]))

(defn- display-name
  [account]
  (str "hi " (:name account)))

(defn greet
  "Greets an account by name."
  [account]
  (str/upper-case (display-name account)))

(defn region []
  (or (System/getenv "SHOP_REGION") default-region))

(defmacro traced [& body]
  `(do ~@body))

(defmulti render :kind)

(defmethod render :text [account]
  (greet account))

(defn find-account [id]
  (repo/find-by-id @directory id))

(deftest greet-test
  (testing "upcases the name"
    (is (= "HI ADA" (greet (->Account 1 "ada"))))))
